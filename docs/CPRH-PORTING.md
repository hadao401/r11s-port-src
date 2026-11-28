# CPU 动态调压（CPRh / CPR3）移植调研记录

目标：让 CPU 电压随频率变化（省电 + 解锁更高频点）。
当前状态：**阶段 1（只读侦查）完成**，CPRh 寄存器可访问性已摸清，遇到硬阻塞点（见最后一节）。

## 1. 硬件结构（来自厂商 4.4 BSP + 本机实测）

| 模块 | 地址 | 说明 |
|---|---|---|
| OSM（Operating State Manager） | `0x179c0000` (0x4000) | 我们已能读写；状态机没跑起来（见 `CPUFREQ-PORTING.md` 附录 B） |
| CPRh apc1（大核 perf/gold） | `0x179c4000` (0x4000) | CPR3 寄存器块 |
| CPRh apc0（小核 pwr/silver） | `0x179c8000` (0x4000) | CPR3 寄存器块 |
| CPR efuse 校准区 | `0x00784000` (0x1000) | 每片独立校准数据 |
| CPRh 核心时钟 | GCC `+0x48008` bit0，`GCC_HMSS_RBCPR_CLK`=59 | 主线无人使能，默认关闭 |
| L2 SAW / APCS | `0x17912000` / `0x179d0000` | 可安全读取（无副作用） |

关键结论：厂商 `cpr3-regulator.c` 里**完全没有 SPMI 操作**，电压是 CPRh 硬件闭环算出、
再驱动 PMIC 的 SAW 输出；sdm660 的 DTB **没有** `vdd-supply`，所以软件只能写 CPRh 的
"每档配置寄存器"，电压由硬件换算。

## 2. 本片 efuse 校准数据（已成功解出，`r11s_fusecpr.c`）

```
fusing_rev=2  speed_bin=1  fuse_combo=10

小核 power/silver（5 档，ref 644/724/788/868/1068 mV）
  corner0: init_volt 614 mV  target_quot 331  ro_sel 7  quot_offset 0
  corner1: init_volt 634 mV  target_quot 365  ro_sel 7  quot_offset 6
  corner2: init_volt 688 mV  target_quot 450  ro_sel 7  quot_offset 17
  corner3: init_volt 758 mV  target_quot 570  ro_sel 7  quot_offset 24
  corner4: init_volt 908 mV  target_quot 797  ro_sel 7  quot_offset 45
  aging_init_quot_diff = -9

大核 perf/gold（5 档，ref 724/788/868/988/1068 mV）
  corner0: init_volt 664 mV  target_quot 525  ro_sel 7  quot_offset 0
  corner1: init_volt 708 mV  target_quot 609  ro_sel 7  quot_offset 16
  corner2: init_volt 788 mV  target_quot 775  ro_sel 7  quot_offset 33
  corner3: init_volt 878 mV  target_quot 930  ro_sel 7  quot_offset 31
  corner4: init_volt 918 mV  target_quot 1004 ro_sel 7  quot_offset 14
  aging_init_quot_diff = +21
```

**这组数据是移植 CPRh 的基础**：它告诉硬件"这一片硅在每档需要多少电压"。
注意大核最高档只要 **918 mV**，远低于厂商 ceiling 表的 988 mV —— 说明我们目前
把大核钉在 2208 MHz 时，实际轨电压（估计 1048–1128 mV）是有余量的，这也解释了
5 分钟满载自校验零错误。

解码规则（vendor `cpr3_read_fuse_param` / `cpr3_convert_open_loop_voltage_fuse`）：
- fuse 每行 64 bit，`readq(base + row*8)`，按 `(row, bit_start, bit_end)` 段拼接；
- 电压 = ref_volt ± steps × 10 mV（6 bit：最高位是符号，低 5 位是步数）。

## 3. CPRh 寄存器可访问性（本机实测，非安全世界）

| 偏移 | 结果 |
|---|---|
| `+0x004` CPR_CTL | 可读：`0xfffffe3e`（loop disabled、idle=31、repeat=0x7FFFFF） |
| `+0x008` CPR_STATUS | 可读：`0x00000001` = **BUSY** |
| `+0x100`、`+0x200` | 可读：0 |
| `+0x300` | **外部中止**（未实现地址 → 同步 abort，insmod 被杀） |
| `+0x800` CONT_CMD | **外部中止** |
| `+0x3000` HW_CLOSED_LOOP | **外部中止** |
| `+0x3A00` CPRH_REG_CORNER(0) | 未测到（0x800 已经先中止） |

结论：从 Linux 非安全世界看，这个 CPRh 块**只露出很小的寄存器窗口**（约 `0x0–0x2FF`），
而"每档电压/闭环"所需的 `0x800`/`0x3000`/`0x3A00` 全部 abort。
厂商内核能写，说明这些地址在厂商环境下要么被 TZ 放行、要么块处于不同的上电/时钟状态。

## 4. 阻塞点（现阶段结论）

**CPRh 路线依赖 `0x800`/`0x3000`/`0x3A00` 这几组寄存器，而它们在非安全世界访问即 abort。**
在没有 TZ 配合的前提下，无法用 CPRh 设置电压。

## 5. 备选路线（建议下一步）

**走 OSM 的 no-TZ 自编程路径**——OSM 本来就是"频率 + 电压"一体的控制器：
它按 LUT 每档的 `volt` 字段（我们的 LUT 行 0 里就是 724 mV）去驱动 APM/SAW，
而 OSM 寄存器区（`0x179c0000`）是**可访问的**。已知需要的 DT 参数都已从厂商 DTB 取得：

```
qcom,l-val-base = <0x17916004 0x17816004>
qcom,apcs-itm-present = <0x179d143c 0x179d143c>
qcom,apcs-pll-user-ctl = <0x1791600c 0x1781600c>
qcom,apcs-cfg-rcgr = <0x17911054 0x17811054>
qcom,apcs-cmd-rcgr = <0x17911050 0x17811050>
qcom,apm-mode-ctl = <0x179d0004 0x179d0010>
qcom,apm-ctrl-status = <0x179d000c 0x179d0018>
qcom,apm-threshold-voltage = <872000>
```

缺口：`qcom,{pwrcl,perfcl}-apcs-mem-acc-cfg`（厂商 DTB 里也没有，因为厂商走 TZ）。
mem-acc 只影响高电压档的电压余量，可以先置 0 试。

## 6. 附带确认的安全事实

- 只使能 `GCC_HMSS_RBCPR_CLK`（不碰寄存器）**安全**，系统无影响。
- 不开时钟就访问 CPRh → 总线挂死 → watchdog 重启（**必须**先开时钟）。
- 模块崩溃/挂死会让同名模块永久卡在 `MODULE_STATE_COMING`，之后 `modprobe` 全部阻塞，
  只能重启清状态（排查时用过 `r11s_cprdump`/`r11s_cpr2`/`r11s_cprrd`/`r11s_cprscan`/
  `r11s_cprcorner` 多个名字绕开）。
- `CPUFREQ_FIX` 的静态满频（大核 2208 / 小核 1843）在这一切实验期间始终有效、未受影响。


---

# 第 2 轮（2026-11-14 晚）：电压控制到底可不可做 —— 结论：不可

## 2.1 电压表：找不到活的可读点

| 尝试 | 结果 |
|---|---|
| 主线 SAW v4.1 AVS 寄存器 `0x17912{900,904,908,90c}` | 全 0（AVS 未配置） |
| APM 块 `0x179d0000`（mode/status 寄存器） | 全 0 |
| APCS SAW `PMIC_STS`(0xC18)/`VCTL`(0x900) | 0 / 0 |
| PMIC SMPS `s1/s2/s3` 的 SPMI `setpoint`(0x41) | 读回 3 —— 与实际 868 mV 不符 |
| 框架 `/sys/class/regulator/*/microvolts` | 872/868/868 mV（**这是唯一可用的参考值**） |

关键寄存器布局（来自厂商 `drivers/soc/qcom/msm-spm.c` 的 saw2_v4_1 表）：
`SECURE=0xC00 ID=0xC04 SPM_STS=0xC0C AVS_STS=0xC14 PMIC_STS=0xC18 RST=0xC1C
VCTL=0x900 AVS_CTL=0x904 AVS_LIMIT=0x908 AVS_DLY=0x90C PMIC_DATA_0..N=0x40..`
（`PMIC_STS=0xC18` 正好等于厂商 panic 寄存器名 `APCLUS0_L2_SAW4_PMIC_STS` 的 0x17912c18 ✓）

## 2.2 电压旋钮：写不进去

实验（`r11s_pmicwr.c`）：对 PM660 `s2`（APC 候选轨）的 setpoint 寄存器写入 vset+2 步，
读回仍是 3，框架读数不变，系统无异常 → **写入被硬件忽略**。

解释：厂商 DTB 里**没有** `spm-regulator` 节点，`spm-regulator.c` 对 SAW 模式的写法
（写 SMPS 的 0x40/0x41）在本机不生效；而厂商 `cpr3-regulator.c` 全程无 SPMI 操作，
电压由 CPRh 硬件闭环驱动 APM。可 CPRh 的 `0x800`/`0x3000`/`0x3A00` 一到就总线中止。

**结论：非安全世界下没有可达的电压执行机构。**

## 2.3 但静态频率已经到顶，而且和"电压是否够"能对上

用本片 fuse 校准 + 厂商档位映射（speed bin 1）核对当前 868 mV 的轨电压：

| 大核档位 | fuse 要求电压 | 当前 868 mV | 余量 |
|---|---|---|---|
| ≤1401.6 | 664 mV | ✔ | +204 |
| ≤1747.2 | 708 mV | ✔ | +160 |
| ≤1958.4 | 788 mV | ✔ | +80 |
| ≤2208 | 878 mV | ⚠ | **-10** |

| 小核档位 | fuse 要求电压 | 当前 868 mV | 余量 |
|---|---|---|---|
| ≤1401.6 | 688 mV | ✔ | +180 |
| ≤1536 | 758 mV | ✔ | +110 |
| ≤1747.2 / 1843.2 | 908 mV | ⚠ | **-40** |

也就是说：**大核 2208 / 小核 1843 都是"略微欠压但实测干净"的状态**
（5 分钟双满频 8 核满载自校验零错误、最高 67 °C）。
若要留余量，建议退一档：**大核 1958.4（+80 mV）、小核 1536（+110 mV）**。

## 2.4 可交付的"动态"部分：频率 DVFS（不需要改电压）

电压锁死 868 mV 时，动态调频依然省电（动态功耗 ∝ f），而且我们**已经能改频率**：
写 APCS PLL 的 L 值 + RCG 的 `0x3`/`0x2` 更新协议。因此下一步可做：
把静态满频换成按负载升降频的驱动（表格取厂商档位），空闲时降到 300 MHz。
这不需要任何新硬件权限，风险很低。


---

# 第 3 轮：先交付"动态调频"（电压不可控下的可行部分）

电压通道确认不可达（见第 2 轮）后，把"动态"落在频率上：**动态功耗 ∝ f**，
所以按负载升降频依然省电。实现为独立内核模块 `r11s-adfreq`（源码 `wifi-port/r11s_adfreq.c`）。

## 3.1 实现要点

- 复用已验证的编程协议：写 APCS PLL `L`（频率 = 19.2 MHz × L），再向 APCS RCG
  的 `CMD_RCGR` 写 `0x3` 并轮询回 `0x2` 完成切换。
- 簇划分（MPIDR/cpu_capacity 实证）：小核 = cpu0,5,6,7；大核 = cpu1,2,3,4。
- 利用率采样：`get_cpu_idle_time_us()` + 墙钟时间。**踩坑**：不能用
  `kcpustat[CPUTIME_IDLE]`——在 NO_HZ 空闲下它不再累加，会给出 0%/100% 乱跳的读数。
- 5 级阶梯（min…max 均匀分布），同一目标连续 2 次才切换；
  **升频立即生效，降频需等 `hold_ms`(500 ms)** —— 否则会出现
  "升频→利用率下降→降频→利用率又上升"的经典振荡（实测抖动到 0x73↔0x10 反复）。
- 档位范围：小核 307.2–1843.2 MHz（L 0x10–0x60），大核 307.2–2208 MHz（L 0x10–0x73）。

## 3.2 实测（本机）

| 场景 | 小核 | 大核 | 温度 |
|---|---|---|---|
| 静置 | 307 MHz | 307 MHz | **54.9 °C** |
| 8 核满载 10 s | 1843 MHz | 2208 MHz | 67 °C（持续满载） |
| 停载 3 s 后 | 307 MHz | 307 MHz | 降回 |

满载期间 60 s 数据完整性自校验（`stresscheck`）零错误；频繁切换后无 dmesg 异常。
对比：满频空闲时温度 63.9 °C → 现在 54.9 °C（**低 9 °C**），这就是省下来的电。

## 3.3 可调参数（运行时）

```
/sys/module/r11s_adfreq/parameters/
  sampling_ms=100  up_threshold=75  down_threshold=25
  up_confirm=2     down_confirm=5   hold_ms=500
  enabled, verbose, dump(写任意值打印当前状态)
```

开机自动加载：`/etc/modules-load.d/r11s-adfreq.conf`（模块装在
`/lib/modules/$(uname -r)/kernel/drivers/clk/qcom/r11s_adfreq.ko`）。
想临时关掉：`echo 0 > /sys/module/r11s_adfreq/parameters/enabled`。

## 3.4 这一步做不了什么

- 电压仍然固定（~868 mV），所以**降频并不会降压**，漏电功耗不变；
  要真正省电还得有 CPRh，而 CPRh 在非安全世界不可达。
- 大核 2208 / 小核 1843 仍处于"略欠压"状态（见第 2 轮余量表），
  如需余量把 `gold.max_l`/`silver.max_l` 下调即可（模块里是常量）。


---

# 第 4 轮：OSM no-TZ 自编程路径（最后一条电压通道）实测

## 4.1 补上了厂商 DT 的 no-TZ 参数

厂商自带一份 sdm660 的 no-TZ 参考配置：
`android_kernel_.../arch/arm64/boot/dts/17021/msm8998-interposer-sdm660.dtsi`。
它的 8 个地址参数与我们此前从 bootbak 厂商 DTB 反推的值**完全一致**，还额外给了
mem-acc 的地址与取值，已全部写入 `sdm660-oppo-r11s.dts` 的 OSM 节点：

```
qcom,osm-no-tz;
qcom,pwrcl-apcs-mem-acc-cfg = <0x179d1360 0x179d1364 0x179d1364>;
qcom,perfcl-apcs-mem-acc-cfg = <0x179d1368 0x179d136c 0x179d1370>;
qcom,pwrcl-apcs-mem-acc-val = <0 0x80000000 0x80000000>, <0 0 0>, <0 1 1>;
qcom,perfcl-apcs-mem-acc-val = <0 0 0x80000000>, <0 0 0>, <0 0 1>;
```
（`l-val-base`/`apcs-cfg-rcgr`/`apm-*` 等 8 个参数节点里本来就有。）

## 4.2 找到端口的真实缺陷：三组 no-TZ 初始化**从未被调用**

`clk_osm_do_additional_setup()` / `clk_osm_program_mem_acc_regs()` /
`clk_osm_apm_vc_setup()` 在端口里**只有定义、没有任何调用点**，而厂商
`clk-cpu-osm.c` 是在 FSM 配置之后依次调用这六次（两簇各三次）。这三组正是
"无 TZ 时自己编程硬件"的核心：**序列器微码、PLL LVAL、mem-acc、APM/GFMUX**。

已按厂商顺序补进 `osm_go_live()` 的 stage 6 之后。效果：触发后
**perfcl 的 PLL L 真的被写成 0x73（2208 MHz）**——no-TZ 路径开始真正碰硬件了。

## 4.3 但仍未成功：OSM 序列器依旧不执行

| 观测 | 值 |
|---|---|
| `ENABLE_REG` | 1（已使能） |
| `PERF_STATE_DESIRED` | 7 / 6（cpufreq 请求满频） |
| `CYCLE_CNT_CTRL` | 0x113（已使能，OSM:XO=10） |
| `CYCLE_CNT_STS` | **恒 0**（不计数） |
| `WDOG_PROGRAM_COUNTER` | **恒 0**（序列器停在 PC=0） |
| FSM 定时器/控制 | 数值正常（`PDN_FSM_CTRL=0x0500003f`、`CC/DCVS/PS_BOOST_TMR*=0x03e807d0` 等） |
| 两簇真实频率 | **都是 599.9 MHz（= GPLL0 安全源）** |
| 两簇 APCS PLL L | 0x10 / 0x73（被写进去了） |
| 两簇 RCG `cfg` | 0x501（src_sel=5，但实际输出走 GPLL） |

结论：**OSM 的硬件状态机始终没有执行**（PC 与周期计数器恒 0），因此
`perf_state_desired` 仍然只是个没人处理的信箱；而且点火后两簇会被赶到 GPLL0
的 600 MHz，比静态配置还慢。已重启恢复（OSM 点火是运行时行为，不持久）。

## 4.4 下一步线索（第 5 轮）

1. `osm_clk_src` 的 RCG 名字是 **`APCS_COMMON_LMH_CMD_RCGR`**（LMH = Limits Manager）。
   厂商的 lmh 驱动（`drivers/thermal/msm_lmh_dcvs.c` 581 行 + `lmh_interface.c` 1244 +
   `lmh_lite.c` 1407）从没移植过，而 OSM 的功能时钟走这个 RCG。
2. 序列器需要的 `RCG_UPDATE(0x3) → RCG_UPDATE_SUCCESS(0x2)` 握手：软件直接写没问题
   （我们自己写成功过），但硬件序列器可能因为 GFMUX/ITM handoff 没配好而卡住
   （`clk_osm_setup_itm_to_osm_handoff()` 也在 `do_additional_setup` 里，现在才第一次被执行）。
3. 检查 APM 是否有电压 ack 通道没建立（APCS SAW 的 `VCTL=0`、`PMIC_STS=0`）。

## 4.5 附带修复

`r11s-adfreq` 的 `cur_l` 缓存会漂移（写完 PLL L 后 RCG 更新偶发超时，导致缓存与硬件
不一致，实测出现"缓存 691 MHz / 实际 307 MHz"）。已改为**每次写完都从 PLL 寄存器回读**。

镜像：`selfbuilt-723-notz3-boot.img`（md5 `b3cb6e29…`，含 DT 参数 + 调用点修复；
当前刷在设备上）。设备已恢复为可用配置：静态满频兜底 + 自适应调频（空闲 307 MHz）。


---

# 第 5 轮：OSM 功能时钟与分阶段诊断

## 5.1 逐项对齐厂商 probe，确认端口还缺什么

厂商 `clk-cpu-osm.c` probe 顺序（no-TZ 相关部分）：

```
setup_fsms ×2 → do_additional_setup ×2 → program_mem_acc_regs ×2 → apm_vc_setup ×2
→ setup_irq ×2 → [qcom,osm-pll-setup] setup_cluster_pll ×2 → panic notifier
→ clk_register ×N → gpll0 set_rate+enable → osm_clk_src set_rate
→ for_each_online_cpu: clk_prepare_enable(cluster clk)   /* Enable OSM */
→ set boot rates → populate_opp_table → of_platform_populate
```

端口里：前三组本轮已补（第 4 轮），`clk_prepare_enable` 在 stage 10/11（✓，
`clk_osm_enable()` = `acd_init` + 写 `ENABLE_REG` + 5us 延时）。
仍缺：**`clk_osm_setup_irq()`（编译器早有警告 "defined but not used"）** 和
**`clk_osm_setup_cluster_pll()`**（后者只在 DT 有 `qcom,osm-pll-setup` 时调用）。

`clk_osm_setup_cluster_pll()` 的作用是把 APCS PLL 切成"OSM 可写"模式：

```
PLL_MODE=0, L_VAL=0x20, USER_CTRL=0x01000008, CONFIG_CTL_LO=0x20004AA8,
PLL_MODE=2 → 等锁定 → 6 → 7
```

而我们实测的 PLL 是 `mode=0x7, user_ctl=0x0000000f, config_ctl=0x200d4828`
（bootloader/TZ 留下的值）。**这可能是序列器无法改写 PLL 的原因**，但改动 PLL
配置有挂死风险，暂未尝试。

## 5.2 OSM 功能时钟（APCS_COMMON_LMH_CMD_RCGR）

`osm_clk_src` 的 regmap 在 **"apcs_common"（0x179d1000）**，不是 OSM 块
（`clk_osm_resources_init` 里用 `virt_base` 建 regmap）。实测：

| 状态 | cmd | cfg | 说明 |
|---|---|---|---|
| 点火前 | 0x2 | 0x105 | src_sel=1（GPLL0）、div 字段=5 |
| 点火后 | 0x2 | 0x102 | src_sel=1、div 字段=2（stage 8 设成 200 MHz） |

RCG 配置正常、`hmss_gpll0_clk_src`(600 MHz) 已使能、`gcc_hmss_dvm_bus_clk` 也被手动
打开过（rate 恒 0，无父时钟），但 **OSM 周期计数器（0x1F04）始终 0、watchdog PC（0x1C74）
始终 0**，`PERF_STATE_DESIRED` 改变对频率毫无影响。

## 5.3 本轮结论

OSM 序列器在此设备上无法从非安全世界跑起来。已排除：
CPRh 寄存器（总线中止）、SPM/SAW（`VCTL=0`/`PMIC_STS=0`）、PMIC SPMI setpoint
（写入被忽略）、APM（全 0）、OSM no-TZ 全套参数与厂商初始化序列（全部执行、
微码已写、mem-acc/APM 已配，序列器仍不执行）。

## 5.4 唯一还没试的组合（下一轮）

`qcom,osm-no-tz` **拿掉**，走"TZ 存在"的分支：这样 `clk_osm_apm_vc_setup()` 会走
`qcom_scm_io_writel()`（**安全世界写**，写 SEQ_REG(72/15/31/76)），而这几个安全写
在本轮之前从未执行过（因为 `apm_vc_setup` 根本没被调用）。厂商在有 TZ 的设备上走的
正是这条路径——TZ 可能就等着接收这几个 APM 参数才会去启动序列器。

这是最后一个物理上说得通的组合，成本：一次刷机（改 DT 一个属性）。


---

# 第 6 轮：TZ（安全世界）路径 —— 同样不通，结论定案

## 6.1 做法

把 DT 里的 `qcom,osm-no-tz` **去掉**，让驱动走"TZ 存在"分支：
`clk_osm_apm_vc_setup()` / `clk_osm_program_mem_acc_regs()` 改用
`qcom_scm_io_writel()` 做**安全世界写入**（写 SEQ_REG(72/15/31/76)、
SEQ_REG(55..58)、SEQ_REG(88)、SEQ_REG(32) 等），期望 TZ 接到这些 APM 参数后
自行启动序列器。这是厂商在有 TZ 的设备上走的路径，也是本项目此前**从未执行过**的分支
（因为这三组函数以前根本没被调用）。

镜像 `selfbuilt-723-tz-boot.img`（md5 `8d65cb31…`）。

## 6.2 结果：与 no-TZ 路径完全一致

| 观测 | no-TZ 路径 | TZ 路径 |
|---|---|---|
| 13 阶段执行 | 全部 rc=0 | 全部 rc=0 |
| `ENABLE_REG` | 1 | 1 |
| `PERF_STATE_DESIRED`（请求满频） | 7 | 7 |
| `CYCLE_CNT_STS` | **0** | **0** |
| 两簇真实频率 | **599.9 MHz（GPLL0）** | **599.9 MHz（GPLL0）** |
| 改变 cpufreq 请求 | 无任何影响 | 无任何影响 |

## 6.3 最终结论（为什么做不到）

SDM660 的 CPU 频率/电压由 **OSM 硬件状态机**统一管理，而该状态机的"程序"和
运行条件由厂商固件侧（TZ/LK/RPM）建立：

1. 非安全世界能把 OSM 的寄存器全部配好（我们已逐项做过：LUT、FSM、序列器微码、
   mem-acc、APM、PLL LVAL、enable），但**序列器始终不执行**（周期计数器与
   watchdog PC 恒 0），`DCVS_PERF_STATE_DESIRED` 只是一封没人拆的信。
2. 唯一剩下的未试项是 `clk_osm_setup_cluster_pll()`（需要 DT `qcom,osm-pll-setup`），
   它会把 APCS PLL 重配成 `USER_CTRL=0x01000008 / CONFIG_CTL=0x20004AA8` 的"OSM
   可写"模式。厂商给的这组值是通用值，与我们这块板的 PLL 现状
   （`user_ctl=0xf / config_ctl=0x200d4828`，由 bootloader/TZ 设定）不同，
   **重配有把簇锁丢失、系统挂死的风险**，且从"序列器不执行"的证据看即便成功也
   未必有用，故未执行。
3. 电压侧同样无路：CPRh 寄存器访问总线中止；SPM/SAW 空闲（`VCTL=0`/`PMIC_STS=0`）；
   PMIC SMPS 的 SPMI setpoint 写入被忽略。

因此**在当前"非安全世界 + 自编译内核"的前提下，动态调压无法实现**。这不是实现难度
问题，而是硬件把这条通路的所有权交给了固件。

## 6.4 已经交付的部分

| 能力 | 状态 |
|---|---|
| 静态满频（大核 600→2208 MHz、小核 1382→1843 MHz） | ✅ 已固化，PMU 实测 + 满载自校验 |
| 自适应调频 DVFS（空闲 307 MHz，满载满频，省 ~9 °C） | ✅ 已固化，`r11s-adfreq` |
| 本片 CPR 校准（efuse 解码，含每档所需电压） | ✅ 已解出并记录 |
| 频率编程协议（PLL L + RCG 0x3/0x2 握手） | ✅ 完全掌握 |
| 电压调节 | ❌ 硬件/固件不允许（本文档全部证据） |

## 6.5 如果以后还想推进

- 需要厂商固件配合（TZ 里的 OSM 服务），例如让 LK/TZ 在启动时以"Android 模式"
  初始化 OSM（可行途径：用 bootbak 的厂商 boot 镜像引导一次，让 TZ 把 OSM 跑起来后
  kexec 到 Linux；但这一步风险很高，且 OSM 状态在 kexec 后是否保留未知）。
- 或者接受现状：频率可调、电压固定。
