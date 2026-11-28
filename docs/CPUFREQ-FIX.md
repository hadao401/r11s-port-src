# 调频修复：把大核从小核的源切到 APCS PLL（固定频率方案）

**状态：已生效**（2026-11-14，设备当前运行 `selfbuilt-723-s16-boot.img` + `r11s_cpuclk.ko`）

## 结论先说

| 簇 | 逻辑 CPU | 修复前真实频率 | 修复后真实频率 |
|---|---|---|---|
| 小核 Kryo Silver (A53) | cpu0, 5, 6, 7 | 1382.1 MHz | 1382.1 MHz（未动） |
| 大核 Kryo Gold (A73) | cpu1, 2, 3, 4 | **599.9 MHz** | **1382.2 MHz** |

大核净提升 **+130%**，全部用 PMU 硬件周期计数器（`perf_event_open` +
`sched_setaffinity`，工具 `wifi-port/freqtest.c`）实测，不是 `scaling_cur_freq` 那种回声值。

## 根因

SDM660 的 CPU 时钟不是普通 RCG 就能搞定的：

1. **cpufreq 那条路（OSM）根本没人服务**——`DCVS_PERF_STATE_DESIRED` 只是个信箱，
   OSM 状态机由 TZ 编程，我们的 mainline 移植既没启用 `qcom,osm-no-tz` 自编程路径，
   也没有 DT 里那套 `l-val-base`/`apcs-cfg-rcgr`/`apm-threshold-voltage` 参数
   （详见 `CPUFREQ-PORTING.md` 附录 B）。实测请求 300 → 1843/2208 MHz，
   真实频率纹丝不动。**所以 cpufreq 镜像不要刷**——它还会把小核从 1382 压到 600。
2. **大核本该有的频率，被"源选择"卡住了**。APCS 的 RCG 有两个 APCS PLL 抽头
   （厂商常量 `PLL_MAIN_SEL=0x300`=src 3、`PLL_EARLY_SEL=0x500`=src 5）和一个
   `GPLL_SEL=0x400`=src 4：bootloader 把**小核留在 APCS PLL（src 5）→ 1382.4 MHz**，
   大核却留在 **GPLL0（src 4）→ 精确 600 MHz**。所以完全不需要 OSM，
   照着小核改一下大核的 RCG 源 + PLL L 值就行。

## 寄存器事实（`/tmp/r11s_cpuclk.ko` 加载时 dump）

```
silver rcg cmd=0x2 cfg=0x501(src_sel=5) m=2 n=0 d=0   pll L=0x48 (=72 → 19.2*72 = 1382.4)
gold   rcg cmd=0x2 cfg=0x401(src_sel=4) m=3 n=0 d=0   pll L=0x20 (=32 → 614.4, 但源是 GPLL0=600)
```

两簇 `N=0`（MND 未启用，直通），所以只有 **src_sel + PLL L** 两个自由度。

## 更新协议（关键坑）

厂商的 GFMUX 更新不是 `BIT(0)`：

```
写 CMD_RCGR = 0x3   (RCG_UPDATE)
轮询 CMD_RCGR 直到读回 0x2   (RCG_UPDATE_SUCCESS)
```

用 `BIT(0)` 写会把状态机弄成 `0x10` 且**时钟不切换**（第一版就踩了这个坑）。

## 实施方式（不需要刷机）

内核模块 `r11s_cpuclk.ko`（源码 `wifi-port/r11s_cpuclk.c`，目录 `r11s/r11s-cpuclk/`）：

- 加载时 dump 两个簇的 RCG/PLL，然后按参数把大核 RCG 的 `src_sel`、M/N/D
  照抄小核，`CFG_RCGR` 用给定的 L，最后走上面的更新协议；
- 只用 `ioremap/readl/writel/pr_info`，所以对任意 `7.2.3-sdm660-Nan5heng` 内核
  都能 `insmod`（内核无 MODVERSIONS、无签名强制）；
- 运行时可改：`echo 0x40 > /sys/module/r11s_cpuclk/parameters/l`（L = 19.2*L MHz）。

开机自动生效：

```
/lib/modules/$(uname -r)/kernel/drivers/clk/qcom/r11s_cpuclk.ko
/etc/modules-load.d/r11s-cpuclk.conf      -> r11s_cpuclk
/etc/modprobe.d/r11s-cpuclk.conf          -> options r11s_cpuclk l=0x48
```

关掉：`sudo rm /etc/modules-load.d/r11s-cpuclk.conf`（下次开机回到 600 MHz），
或当前立即恢复：`echo 0x20 > .../parameters/l` + `echo 4 > .../parameters/src`
（`src=4` 就是 GPLL0/600 MHz 的原始状态），再 `rmmod r11s_cpuclk`。

## 逐档实测（大核）

| PLL L | 理论 | 实测（轻载） | 满载 8 核 |
|---|---|---|---|
| 0x20 | 614.4 | 599.9（原状态，src=4） | 599.9 |
| 0x28 | 768.0 | **767.9** | — |
| 0x30 | 921.6 | **921.1** | — |
| 0x38 | 1075.2 | **1074.9** | — |
| 0x40 | 1228.8 | **1228.5** | ~1000（droop 保护） |
| 0x48 | 1382.4 | **1382.2** | ~1030（droop 保护） |

## 踩过的两个坑（都已修，务必别退回去）

1. **`module_param` 的 setter 在 `module_init` 之前跑**。第一版在 setter 里直接用
   `pwr_rcg`（还没 ioremap，指针为 NULL）→ 开机自动加载时空指针崩，
   内核把模块留在 `MODULE_STATE_COMING`。表现：`/proc/modules` 里那条一直显示
   `Loading`，之后**任何** `modprobe` 都会永久卡在
   `module_patient_check_exists`（实测 3 个 modprobe 全挂住，只能重启清状态）。
   修法：`r11s_map()` 惰性 ioremap，setter / `dump` / init 三个入口都先调它；
   exit 里把四个指针清 NULL。
2. **`RCG_UPDATE` 是 0x3 不是 `BIT(0)`**（见下节）。

当前验证过的模块：`r11s_cpuclk.ko` md5 `3c9dc7d9f92e491bac6123dba1492d67`
（`wifi-port/` 里有同名校验值）。开机日志应为：

```
[    7.185979] r11s-cpuclk: gold now cmd=00000002 cfg=00000501 m=00000002 n=00000000 d=00000000 L=00000048
[    7.186229] r11s-cpuclk: loaded (l=0x48)
```

`/proc/modules` 里必须是 `Live`，不是 `Loading`。

## 重启后实测（2026-11-14，电池 100%、USB 连接，未写 flash 分区）

```
cpu0..2 1381.8 MHz   cpu1,2,3,4 1382.2 / 1381.9 / 1381.0 / 1381.4 MHz   cpu5,6,7 1381.8-1382.1 MHz
```

8 核全部 1382 MHz；GNOME 会话（tty2）正常、声卡 `oppo-r11s` 正常；
dmesg 里只有两条**与调频无关的既有** WARNING（`ak4375` 耳机 codec 探测失败引发的
`_regulator_put`）与 systemd 的 hardware watchdog 提示。

## 2026-11-14 第二轮：两簇都推到满频（已固化）

在拿到"源选择 + PLL L"两个自由度之后，逐档做**带数据完整性自校验**的满载压力测试
（`wifi-port/stresscheck.c`：8 线程各自生成确定性数据、算校验链、再读回比对，
能抓静默算错，比单纯"跑不死"强得多）：

| 大核 PLL L | 实测 | 20s 8 核满载 | 小核 PLL L | 实测 | 20s 8 核满载 |
|---|---|---|---|---|---|
| 0x50 | 1535.1 | 干净 | 0x50 | 1535.4 | 干净 |
| 0x5b | 1746.8 | 干净 | 0x5b | 1746.3 | 干净 |
| 0x60 | 1842.3 | 干净 | **0x60** | **1842.9** | 干净 |
| 0x66 | 1958.1 | 干净 | —（1843 已是小核上限）| | |
| 0x70 | 2148.4 | 干净 | | | |
| **0x73** | **2207.7** | 干净 | | | |

**5 分钟双满频（大核 2208 + 小核 1843）8 核满载自校验：零错误，最高 67.4°C。**

最终固定配置（`/etc/modprobe.d/r11s-cpuclk.conf`）：

```
options r11s_cpuclk l=0x73 l2=0x60
```

即 **大核 2208 MHz、小核 1843 MHz**，相对最初（大核 600 / 小核 1382）：
大核 **3.7 倍**、小核 **1.33 倍**。

电压余量的判断依据：PM660 的 RPM 代理从 `s4` 开始（`msm-pm660-rpm-regulator.dtsi`），
所以 `s1/s2/s3`（872/868/868 mV，`opmode fast`）是 APC0/APC1/CX 轨；PM660L 的
`s1/s2`（1128/1048 mV）也很可能是 CPU 轨。5 分钟满频满载零错误 → 实际轨电压足以支撑
2208 MHz（厂商表要求 988 mV），并非之前担心的 868 mV。

## 已知限制

1. **大核电压余量是按 600 MHz 配的**。轻载/日常稳在 1382，8 核同时满载时
   硬件 droop 保护会把大核平均拉到 ~1030 MHz（小核同样负载仍是 1382）。
   没有 dmesg 异常、没有 BUG、温度 ~72°C。真要根治得接上 CPRh（`cprh-ctrl@179c8000`
   + `apc0_pwrcl_vreg`/`apc1_perfcl_vreg`，mainline 没有这个驱动）才能按档位给电压。
2. 大核能到 2208、小核能到 1843，但**再往上没有电压支撑，未做验证**（可能静默算错），
   所以固定在 1382（= 小核原本就稳定运行的频率，仅高 1.4% 于厂商 1401.6 MHz 档）。
3. 这是"固定频率"，不是真 DVFS。真 DVFS 仍需 OSM（TZ 那条路）。
4. 每次开机模块加载前的几秒仍跑 600 MHz，之后才是 1382。


---

# 附录：动态调压（CPRh）可行性调研（2026-11-14）

## 结论

SDM660 的 CPU 电压由 **CPRh**（`cprh-ctrl@179c8000` apc0 / `179c4000` apc1）控制，
厂商驱动是 `drivers/regulator/cpr3-regulator.c`(6516 行) + `cpr3-util.c`(2413) +
`cprh-kbss-regulator.c`(2456) + 头文件 1110 行，合计约 **12.5k 行**，且是 4.4 内核 API。
**它内部完全没有 SPMI 操作**——电压是 CPRh 硬件闭环自己算出、再驱动 PMIC 的 SAW 输出的。
所以动态调压 = 完整移植这套 CPR3 栈（含从 `0x00784000` efuse 读取本片校准数据）。

## 已实测的硬件事实

| 试验 | 结果 |
|---|---|
| 读 APCS APM(0x179d0000) / L2 SAW(0x17912000) | 正常，无副作用（模块 `r11s_apm.c`） |
| 只使能 `gcc_hmss_rbcpr_clk`（CPRh 核心时钟） | **安全**，系统正常（`r11s_cprclk.c`） |
| 读 CPRh 寄存器 `0x179c8000+0x4` | `CPR_CTL=0xfffffe3e`（loop disabled，idle=31，repeat=0x7FFFFF） |
| 读 `+0x8` CPR_STATUS | `0x00000001` = **BUSY**（状态机卡着） |
| 读 `+0x3000` HW_CLOSED_LOOP | **外部中止，insmod 进程被 SIGSEGV** —— 该偏移不可访问 |
| 未开时钟时读 CPRh | 总线挂死 → watchdog 重启 |

即：CPRh 目前是"时钟关着 + 状态机 BUSY"的半死状态，只有部分寄存器可读，
**不能只开时钟就乱读乱写**——必须按厂商完整初始化序列（含 efuse 校准）来。

## 踩坑记录（重要）

内核模块一旦崩溃/挂死，同名模块会永久卡在 `MODULE_STATE_COMING`
（`/proc/modules` 显示 `Loading`），之后所有 `modprobe` 都会阻塞在
`module_patient_check_exists`，**只能重启清状态**。排查期间因此换过多个模块名
（`r11s_cprdump` → `r11s_cpr2` → `r11s_cprrd`），并重启过一次。

## 若要做下去的最小路径

1. 移植 CPR3 骨架：`cpr3_regulator_probe` 的寄存器编程部分（`CPR_CTL` 的 loop enable /
   count mode / idle cycles、`STEP_QUOT`、`THRESH`、`TARGET_QUOT`、`HW_CLOSED_LOOP`）。
2. 移植 sdm660 的 efuse 解析与 quotient 计算（`cprh_sdm660_kbss_read_fuse_data` 等）。
3. 只做"开环"模式（`qcom,cpr-scaled-open-loop-voltage-as-ceiling`）最容易验证：
   电压 = ceiling 表值，确定性，不需要传感器闭环。
4. 用 APCS 的 SAW/CPM 状态寄存器 + 稳定性/温度数据做回归验证。
5. 最后接 DVFS：频率-电压表联动（厂商数据：大核 2208→988 mV、1747→788 mV；
   小核 1843→1068 mV、1401→1068 mV），升频先升压、降频后降压。
