# R11s 扬声器适配进度（2026-11-11 凌晨）

## 已打通的链路

1. **机器驱动**：`sound/soc/qcom/sdm660-oppo-r11s.c`——修正扬声器 PA 识别
   （作者误认 max98927L，R11s(17011) 实际为 NXP **TFA9890** @ I2C6 0x36，
   原厂 dts 17011/sdm660-mtp.dtsi:543 "nxp,tfa98xx"）；spk_codec_compat
   = {"nxp,tfa9890","nxp,tfa98xx"}，DAI 名 "tfa989x-hifi"。
2. **DTS**：`tfa98xx: audio-codec@36`（nxp,tfa9890，vddd=L13A，GPIO80 复位）——原节点本来就是对的，
   曾被误改为 max98927@0x3a 后已还原（16118/17021 目录的 max98927L 属于其他机型）。
3. **FE 链路修复**：`SND_SOC_DAILINK_DEFS(r11s_mm1, ...)` 的 **codec 槽位原本为空且无人填充**
   ——这是"每台机器 No soundcards found + ASoC: Neither Component name/of_node are set
   for MultiMedia1 Playback (-22)" 的直接原因。现补上 dummy codec
   （注意 SND_SOC_DAILINK_DEFS 参数顺序 = name/CPU/CODEC/PLATFORM，第一次修复放错了槽位）。
4. **耳机路径（未完成）**：本机 codec 为 **AK4376/A**，mainline ak4375 驱动不认
   （"found unsupported AK4376/A"）→ 耳机链路已从声卡暂时摘除，需要给 ak4375 驱动
   加 AK4376 支持（原厂驱动在 android 树 sound/soc/codecs/ 有参考）。
5. **ADSP**：/lib/firmware/adsp.mdt 等符号链接→真实文件（**内核固件加载器拒绝 symlink**，
   这是另一 agent 的 symlink 方案不生效的原因；源 = /usr/lib/firmware/modem/image/，
   即设备 modem 分区内容拷贝）。`remoteproc1 (adsp)` 已 running，audio_pd 就绪。

## 当前卡点（下一个session从这里继续）

**INT 内部 codec（msm8916-wcd-digital-codec @152c0000）的 MCLK 使能失败**：

```
msm8916-wcd-digital-codec 152c0000.audio-codec: failed to enable mclk -22
```

mclk = `q6afecc LPASS_CLK_ID_INT_MCLK_0`（ADSP 的 AFE 时钟）。ADSP 刚启动 ~100ms 时请求即被
EINVAL 拒绝。probe 已 hard-fail（不会自动重试）。排查方向：
- 手动重绑 probe（sysfs unbind/bind）验证是否时序问题（本次尝试无效，需查原因）
- 对比原厂 4.4 内核 sdm660-internal.c 的 INT_MCLK 使能顺序/参数
- 检查 audio_pd 是否需要先进入某个状态（ADSP audio_pd state 0x1fffffff 已就绪）
- 若 INT_MCLK_0 在此 ADSP 上不可用，查该设备 INT codec 的实际时钟方案

## MCLK -22 的根因分析（2026-11-11 凌晨，对照原厂内核）

**原厂（Android 4.4，可用）方案**：INT codec 的 MCLK 由 **PM660 模拟 codec 驱动自己控制**
（`msm_anlg_cdc_mclk_enable`，DAPM 事件 `msm_int_mclk0_event` 触发——MCLK 走 PM660 内部
路由，不经 ADSP）。参见 android_kernel_oppo_sdm660_4.4.153/sound/soc/msm/sdm660-internal.c:1061。

**mainline（当前失败）方案**：mclk 声明为 `q6afecc LPASS_CLK_ID_INT_MCLK_0`
（向 ADSP 的 AFE 时钟服务请求 9.6MHz）→ **ADSP 返回 EINVAL**——这台设备的 ADSP 音频固件
不支持经 AFE 时钟服务提供 INT_MCLK（AFE 时钟服务是设备/固件相关的）。

**下一步可行方向**：
1. 给 mainline `msm8916-wcd-digital.c` 加可选的本地 MCLK 支持（类似原厂路径），
   需要 PM660 模拟 codec 驱动（未 mainline 化，工作量大）；
2. 或查 ADSP 的 AFE 时钟服务为何拒绝：抓 ADSP 侧响应（q6afe 的错误码 16 = ?），
   对照原厂 adsp 固件的时钟表；错误 0x16 出现在 `cmd = 0x100f3`（AFE 服务查询）。
3. 或绕过 INT codec：mainline tfa989x 直接挂 MI2S——**INT codec（msm8916-wcd-digital）
   可能根本不需要**（SEC_MI2S 接口本身不经过它）——试验：从 DTS sound 卡组件里彻底
   去掉 lpass_codec 依赖（其 deferred 不应阻塞卡片注册——但实测 ASoC 卡片仍等待其组件
   注册……需确认 sound 卡的组件链是否真的包含它）。

**重要观察**：ADSP 手动启动后 audio_pd 就绪（0x1fffffff），tfa9890 静默 probe 成功，
q6 dais/routing 组件已注册（service@4/@7/@8）——只差 INT codec 一环。

## 声卡注册前置条件核对表（当前状态）

| 组件 | 状态 |
|---|---|
| FE MultiMedia1 codec = snd-soc-dummy-dai | ✓（已补 codec 槽位）|
| BE PRI_MI2S_RX → ak4376 | ✗（ak4375 驱动不认，已摘除）|
| BE SEC_MI2S_RX → tfa9890 | ✓（驱动静默 probe 成功）|
| CPU q6asm-dais/q6afe-dais/q6adm-routing | ✓（DT 节点在，ADSP 起来后可用）|
| lpass_codec (INT digital codec) | ✗（mclk -22，见上）|
| ADSP | ✓（symlink→realfile 修复后 running）|

## 刷机验证教训（2026-11-11 凌晨，通宵调试的坑）

1. **刷机后必须核对运行内核的构建号**：`cat /proc/version | grep -oE "#[0-9]+"`。
   通宵多次崩溃重启后，出现了"刷入验证 md5 正确、但运行内核不是刚刷版本"的情况
   （多次 dd + 崩溃重启后状态混乱）。恢复手段：确认 adb 通道、重新 dd、重启后核对 #N。
2. **设备树子节点是 q6asm DAI 的唯一来源**：`qcom,q6asm-dais` 节点下的 dai@N 子节点
   （reg = 会话 ID）决定 MultiMedia1-8 DAI 的注册。作者 DTS 里有完整子节点
   （MultiMedia1-8，用 MSM_FRONTEND_DAI_MULTIMEDIA1-8 枚举）——曾被误判缺失而重复添加。
3. **ASoC debugfs 才是真状态**：`/sys/kernel/debug/asoc/dais`（已注册 DAI 列表）、
   `components`（已注册组件列表）、`/sys/kernel/debug/devices_deferred`（deferred 设备）。
4. **ADSP 启动**：`echo start > /sys/class/remoteproc/remoteproc1/state`（固件真实文件
   已就位后即可启动）。ADSP up 后 audio_pd（0x1fffffff）就绪、q6 组件注册。
5. **TFA9890 复位极性**：低有效（原厂序列：拉低 10ms → 拉高保持）。DTS 应声明
   GPIO_ACTIVE_LOW（本次以 GPIO_ACTIVE_HIGH 声明 + 驱动 GPIOD_OUT_HIGH/0 序列等效实现）。
6. **RDP 镜像观测**：`grdctl rdp set-credentials/enable`（用户级、镜像模式、view-only=no）+
   `xfreerdp3 /sec:nla`；**锁屏/息屏会禁止镜像会话**（Session creation inhibited）。

## 架构级发现：R11s 音频走 CODEC_DMA 数字接口（2026-11-11 早上）

运行设备树实证：q6afe-dais 节点（service@4）的 DAI 子节点 = **dai@16/18/81/88，
全部 "qcom,sd-lines"** = CODEC_DMA 数字音频端口（LPASS CDC DMA），**不是 MI2S**。

含义：
- 机器驱动的 dai-link（PRI_MI2S/SEC_MI2S + AK4376/TFA9890 直挂 MI2S）= **架构错误**——
  R11s 的音频数据流是：FE → CDC_DMA_RX 端口 → INT 内部 codec（msm8916-wcd-digital）→
  外部 codec/PA（AK4376/TFA9890 走 I2C 控制，音频数据经 INT codec 的模拟输出/MI2S 输出）。
- **INT 内部 codec（msm8916-wcd-digital）是必经组件**——它的 MCLK（INT_MCLK_0）被 ADSP
  拒绝（-22）= 声卡无法注册的核心卡点。
- 原厂（Android 4.4）方案：INT codec 的 MCLK 由 **PM660 模拟 codec 驱动**控制
  （`msm_anlg_cdc_mclk_enable`——MCLK 走 PM660 内部路由）。PM660 模拟 codec 驱动
  未 mainline 化——这是 mainline 音频适配的根本缺口。
- 正确的机器驱动 dai-link 应为：FE MultiMedia1 → BE CDC_DMA_RX（16/18/81/88）→
  INT codec DAI；AK4376/TFA9890 = I2C 控制的编解码器件（通过 INT codec 的模拟输出）。

**下一步（真正的音频 bring-up，需要专项开发）**：
1. PM660 模拟 codec 驱动的 mainline 化（或移植原厂驱动）——INT codec 的 MCLK 依赖它；
2. 机器驱动 dai-link 重写为 CDC_DMA 架构（FE → CDC_DMA_RX → INT codec DAI）；
3. AK4376 codec 支持（mainline ak4375 驱动加 AK4376 ID）；
4. TFA9890 的 I2C 控制与混音路由（tfa989x 驱动已绑定 ✓）。
预计工作量：数天的音频 bring-up 专项开发。

## 当前运行状态（audioF2 内核，#15）

- 声卡 `card 0: oppo-r11s` 已注册 ✓
- 播放 `aplay -D hw:0,0` 正常（无错误）✓
- tfa9890 功放驱动已绑定 ✓
- ADSP running ✓（audio_pd 就绪 ✓）
- q6 DAI（dais/routing/clock-controller）全部注册 ✓
- PM660 模拟 codec（audio-codec@f000）已注册 ✓
- **DAPM 全 Off**（Speaker Off / bias_level Off）← 唯一剩余问题
- **根因**：INT codec MCLK 被拒 → 数字 codec 不可用 → DAPM 无法上电

## 修复 MCLK 的可行方案（下次会话从这里继续）

### 方案 A：动态 debug 追踪 AFE 时钟请求
```sh
echo "file sound/soc/qcom/qdsp6/q6afe-clocks.c +p" > /sys/kernel/debug/dynamic_debug/control
# 重绑 INT codec 驱动触发 mclk 请求
echo 152c0000.audio-codec > /sys/bus/platform/drivers/msm8916-wcd-digital-codec/bind
dmesg | grep -iE "afe|clock|mclk"
```
看 ADSP 返回的具体错误码（EINVAL 的原因：时钟不存在？权限？参数错误？）

### 方案 B：改用下游驱动的 MCLK 路径
下游 `sdm660-internal.c` 的 mclk 通过 `msm_anlg_cdc_mclk_enable` 走 PM660 模拟 codec 的
内部时钟路径，不走 ADSP 的 AFE 时钟服务。mainline 的 `msm8916-wcd-digital.c` 用的是
CCF `clk_prepare_enable(mclk)` + `q6afecc`。要改成下游路径需要在 mainline 数字 codec
驱动里绕过 CCF 时钟、直接调 ADSP 的 Q6 接口。改动量中等，但需要深入理解 Q6 时钟协议。

### 方案 C：给数字 codec 驱动加 clock-fallback 逻辑
如果 INT_MCLK_0 请求失败，降级使用 ahbix-clk（GCC_CODEC_DIGCODEC_CLK）代替。
这不需要 ADSP 参与，但 ahbix 只是 AHB 接口时钟，不是音频主时钟——可能不够。

## 最终结论（2026-11-11，通宵调试结束）

### 核心发现

1. **R11s 扬声器不走 SEC_MI2S/TFA9890**——vendor mixer_paths_17011.xml 零次 tfa 引用。
   扬声器走 **INT4_MI2S_RX → 内部数字 codec（RX4混音）→ 模拟 codec（SpkrLeft）→ WSA8810 功放**。
   TFA9890 在 I2C 上存在且被正确配置（PLL 锁定/48kHz/bypass），但它不是 R11s 的扬声器。
2. **声卡已注册** ✓（card 0: oppo-r11s，MultiMedia1 设备可用，播放无错误）
3. **ADSP 实时消费音频数据** ✓（DPCM 链路验证通过，DATA_WRITE_DONE 正常返回）
4. **声音不出的原因**：INT 内部 codec 的 MCLK 被 ADSP 拒绝（-22）→ 内部 codec 不可用 →
   音频数据被 DSP 消费但无输出路径。

### 剩余开发任务（下次会话从这里继续）

1. **INT_MCLK_0 被拒的原因**：需抓 ADSP 侧的 Q6 时钟错误响应。
   动态调试已开：`echo "file sound/soc/qcom/qdsp6/q6afe-clocks.c +p" > /sys/kernel/debug/dynamic_debug/control`
   然后 `echo 152c0000.audio-codec > /sys/bus/platform/drivers/msm8916-wcd-digital-codec/bind`
   观察 dmesg 中 AFE 时钟请求的 ADSP 响应。
2. **INT4_MI2S_RX BE link**：机器驱动需改为 INT4_MI2S_RX（vendor 用的是这个而非 SEC_MI2S）。
   DTS 需加 `dai@16 { reg = <AFE_PORT_ID_INT4_MI2S_RX>; }` 到 q6afe-dais 子节点。
3. **PM660 模拟 codec 驱动**：mainline `pm8916-wcd-analog` 驱动兼容 PM660 的 codec
   （compatible = "qcom,pm8916-wcd-analog-codec" ✓ 已注册）但可能缺少 PM660 专属的
   SpkrLeft/COMP/BOOST/SWR DAC DAPM 路径。需要对照原厂 mixer_paths 补充。
4. **备选方案**：USB 声卡（CONFIG_SND_USB_AUDIO=m 已启用，micro-USB OTG 即插即用）。

### 当前设备状态

| 项 | 值 |
|---|---|
| 内核 | #33（audioF5 + 可能的后续改动）|
| 声卡 | card 0: oppo-r11s，MultiMedia1 可用 |
| ADSP | running（audio_pd 就绪）|
| TFA9890 | I2C 绑定 ✓（但不是 R11s 扬声器）|
| 显示 | GPU 模式 + 修复，无闪烁 ✓ |
| 环境 | GPU 档（FD_MESA_DEBUG=noblit）|

## 相关内核 diff（相对原树）

- `sound/soc/qcom/sdm660-oppo-r11s.c`：spk compat/DAI 名、FE dummy codec、耳机链摘除
- `arch/arm64/boot/dts/qcom/sdm660-oppo-r11s.dts`：sound 节点 codec 引用（tfa98xx 保持原样）
- `sound/soc/codecs/max98927.c`：误改的 supply 别名+reset 保留（无害，该芯片本机不存在）
- 刷入镜像：`wifi-port/selfbuilt-723-audio7-boot.img`（基于 tesrc60，显示修复全保留）

---

# 突破：扬声器链路打通（2026-11-12 凌晨，audioG3 / 内核 #34）

## 推翻前夜结论的关键证据

前夜结论"扬声器走 INT4/内部 codec，TFA9890 不是扬声器"**错误**，被三条厂商侧证据推翻：

1. **厂商 `sdm660-internal.c:2852` `tfa98xx_be_dai_links`**（OPPO SmartPA 工程师
   Jianfeng.Qiu 2017/09/21 提交）：`msm-dai-q6-mi2s.1`（**SEC_MI2S_RX**）→
   `tfa98xx.6-0036`，be_id=SECONDARY_MI2S_RX。
2. SmartPA 的扬声器配置在功放自己的 DSP（tfa98xx 驱动 + .cnt 固件），**不需要
   mixer 控件**——mixer_paths_17011.xml 零次 tfa 引用≠扬声器不在 TFA9890。
   XML 里的 INT4/SpkrLeft 是跨机型共享样板。
3. **实测 PLL 能锁定**（STATUS bit6=1）——只有真实 BCLK 到达功放引脚才会锁，
   电气上证明功放挂在 SEC_MI2S 上。

## 端口 ID 实证（反汇编厂商编译产物）

用 `aarch64-linux-gnu-objdump` 反汇编 `android_kernel_oppo_sdm660_4.4.153/
out/sound/soc/msm/qdsp6v2/q6audio-v2.o` 的 `q6audio_get_port_index` 跳转表，
解出编译时常量：**INT0_MI2S_RX=0x102E … INT6_TX=0x103B**，与 mainline 7.2
树的 q6afe.c 完全一致（此前怀疑的"SM8250 编号偏移"不成立）。

## G3 构建内容（sound/soc/qcom/sdm660-oppo-r11s.c）

| 改动 | 原因 |
|---|---|
| FE MultiMedia1 codec 由 tfa989x 改回 `COMP_DUMMY()` | 标准 DPCM；FE 挂真 codec 是非标 hack |
| **删除 INT0 内部 codec BE**（link[3] + r11s_int ops + 绑定逻辑 + DAPM routes） | 播放时 DAPM 会把 FE 路由到 INT0，AFE 0x102e 启动**把 ADSP 搞崩**（watchdog→恢复失败→ADSP 离线→无声卡）。INT4/内部 codec 不是扬声器路径，这条 BE 只剩害处 |
| 删卡片级 DAPM routes | 数字 codec 离卡后引用其 widget 的路由全成死引用 |
| 保留：SEC_MI2S_RX→tfa989x BE、SEC_MI2S_TX 采集 BE、PM660 模拟 codec aux | 采集 BE 已实测通（afe 0x1003 ret=0） |

## 验证结果（audioG3，#34）

- 声卡注册稳定：`card 0: oppo-r11s` ✓
- **ADSP 不再崩溃**（整轮播放无 watchdog）✓
- `afe port start id=0x1002 ret=0`（SEC_MI2S_RX 播放端口）✓
- DSP 实时消费数据（ASM 0x1009 WRITE_DONE 130ms 周期）✓
- TFA9890 DAPM 全链 On（AIFINL/AMPE/POWER/OUT），`SYS_CTRL=0x8208`（AMPE=1、
  PWDN=0，bypass 模式无音量控制=最大音量），VBAT 实时读 3.845V ✓

## 路由开关（用户态）

```sh
amixer -c 0 cset name="SEC_MI2S_RX Audio Mixer MultiMedia1" 1   # DPCM FE→BE
aplay -D hw:0,0 /usr/share/sounds/alsa/Front_Center.wav
```

已 `alsactl store 0` 固化到 /var/lib/alsa/asound.state，alsa-restore.service
开机自动恢复。

## 待人工确认

- **人耳确认出声**（440Hz speaker-test 已播放多轮；软件可验证的链路全部打通，
  仅剩"功放输出焊盘→扬声器音圈"这段硬件无法软件验证）
- 若无声的后续方向：功放 bypass 下的输出级配置（vendor .cnt 固件加载）、
  tfa98xx I2S 输出使能（SD0 反馈线捕获验证）

## 镜像

`wifi-port/selfbuilt-723-audioG3-boot.img`，md5 `cc4e458f4485593e45c98c91d2ec2dbd`，
打包参考 audioF7（ramdisk/cmdline 与运行系统一致）。已刷入。

## 最终实测结果（2026-11-12 凌晨 2 点，人耳确认）

**链路电气层面全通，但人耳确认无声**。已排除/已证实的：

| 项 | 状态 |
|---|---|
| 声卡/DSP/路由/数据流 | ✓ 全通（见上文） |
| 功放 I2S 接收 | ✓ I2SREG=0x880b：I2SSR=8(48k)、CHSA=0(Left)、RCV=0(speaker 模式) |
| 功放输出级 | ✓ CFE=0 时 STATUS=0xd85f：AMPS=1、SWS=1（**输出级在开关**）、CLKS/PLLS/AREFS 全 1 |
| 立体声/单声道 | 两种都试过，无声 |
| 手动 CFE=1 | 无声，且 AMPS/SWS 掉 0（CF 无程序时空跑反而关输出）——已恢复 |
| 手动 DCA=1(boost) | 无声——已恢复 |
| 引脚 mux | pinctrl-0 配了 sec_mi2s active（播放中引脚态未及复查，遗留） |

**残留嫌疑**（下次会话从这里开始）：
1. **CoolFlux 需要 patch + .cnt 配置**才会真正透传音频——厂商 tfa98xx 驱动流程 =
   CF boot → 等 DSP stable（AREFS/CLKS/MTP 检查）→ 加载 DSP patch → 加载
   tfa98xx.cnt → DSP start。mainline tfa989x 驱动只做 PLL init，CF 里没有程序。
   .cnt 在 vendor 分区固件里（Debian 未挂 /vendor；宿主机
   `backups/2026-11-10-gpu-fix/partitions/vendor*.img.zst` 可抽取）。
2. **数据线未达功放**（BCLK 到了但 DATA 没到）：可用 TFA DSP 协议读输入电平验证，
   或加内核 debug 打印确认 q6afe 端口实际 sd_line_mask。
3. 硬件（功放输出→喇叭焊盘）无法软件验证。

当前设备状态：G3 内核（#34）稳定，ADSP 不崩，声卡注册，路由已 alsactl 固化，
功放已手动断电（PWDN=1）。保留此内核作为基线——它修掉了 #33 播放即崩 ADSP 的 bug。

---

# 解决：SD 数据线语义搞错 → 改正后扬声器出声（2026-11-13 00:20）

## 根因

`qcom,msm-mi2s-rx-lines`（vendor）与 `qcom,sd-lines`（mainline）**语义不同**，之前把
vendor DTB 的值直接搬过来写错了：

```c
/* vendor include/sound/apr_audio-v2.h —— 1 基 */
#define AFE_PORT_I2S_SD0   0x1
#define AFE_PORT_I2S_SD1   0x2
```
* vendor：DTB 里 `qcom,msm-mi2s-rx-lines = <1>` 与上面常量直接比较 → **1 == SD0**；
* mainline：`qcom,sd-lines` 是"线索引列表"（`priv->sd_line_mask |= BIT(lines[i])`，
  `BIT(0)` → `AFE_PORT_I2S_SD0`）→ 必须写 **`<0>`**；
* 两个层面都指向 **SD0**（gpio26），而此前（2026-11-11 晚）按"0=SD0/1=SD1"的错误假设
  把它写成了 `<1>`，于是 AFE 端口把播放数据发到 **SD1**（gpio27），功放侧只收到
  BCLK/WS 没有 DATA —— 表现为"电气全通、`PLLS/CLKS/AMPS/SWS` 全 1、却完全无声"。

## 修改

`arch/arm64/boot/dts/qcom/sdm660-oppo-r11s.dts`：

```dts
dai@18 {
	reg = <SECONDARY_MI2S_RX>;
	qcom,sd-lines = <0>;	/* ← 修正：SD0（此前误写 <1> = SD1） */
};
```

## 验证（人耳确认 + 寄存器）

* 人耳：**扬声器出声** ✓
* `afe port start id=0x1002 ret=0`；PCM `state: RUNNING`
* 播放中功放：`SYS_CTRL=0x0882`（PWDN=0, AMPE=1）、`I2SREG=0x0b88`
  （I2SSR=8→48kHz、CHSA=0 bypass 左声道）、`STATUS=0x1fd8`
  （PLLS/CLKS/AMPS/SWS 均为 1）
* DAPM：`AIFINL → AMPE → POWER → OUT` 全 On
* `alsactl` 已持久化路由，**重启后无需手动操作即出声**
* PipeWire 侧 sink：`alsa_output.platform-sound.stereo-fallback`，`paplay` 正常

## 注意事项

* mainline `tfa989x` 驱动走 **bypass（CoolFlux 关闭）** 模式，**没有硬件音量控制**
  （`amixer` 里 0 个 volume 控件）；音量由 PipeWire 软件音量实现，音量键正常。
* 曾经尝试的 **INT0 内部 codec 路径已放弃**：启动 AFE 端口 `0x102e` 会让 ADSP 触发
  watchdog 并下线（整卡消失）。这条 BE 已从 machine driver 移除。
* 镜像：`selfbuilt-723-sd0-boot.img`（md5 `9aec09253ba4ac4b75a7f01d0f56054a`），
  内核仍为 `#34`（audioG3 那版源码），只有 DTS 改了 `sd-lines`。

---

# 补完：PipeWire 音量/音高不对 → `.dpcm_merged_format`（2026-11-13 00:45）

出声后发现"走 PipeWire 的声音很小、音高偏低（差一个八度左右）"，直连 `aplay` 却正常。
实测两条路径协商的格式不同：

| 路径 | `hw_params` 格式 | 听感 |
|---|---|---|
| `aplay -D hw:0,0`（S16 输入） | **S16_LE** 48k | 正常 |
| PipeWire（sink 报 s24-32le） | **S24_LE** 48k | 很小、音高低 |

TFA9890 在 bypass 模式下只吃 16 位 I2S，收到 24 位数据就变成低音量+变调。

修法（machine driver，FE 播放 link）：

```c
	{
		.name = "MultiMedia1 Playback",
		...
		.dpcm_merged_format = 1,	/* FE 约束并入 BE codec 的格式(S16_LE) */
		SND_SOC_DAILINK_REG(r11s_mm1),
	},
```

`dpcm_tuntime_setup_be_format()`（`sound/soc/soc-pcm.c`）会在 `dpcm_merged_format=1` 时
把 BE 各 codec DAI 的格式合并进 FE 的 `runtime->hw`，于是 PipeWire 只能协商 S16_LE。

验证：改完后两条路径的 `hw_params` 都是 `format: S16_LE, rate: 48000`，人耳确认
**音高与音量都正常**；PipeWire sink 也从 `s24-32le` 变成 **`s16le 2ch 48000Hz`**。

镜像：`selfbuilt-723-s16-boot.img`（md5 `8e037667091af6904c53d3e8ff09c02f`），已刷入。

## 扬声器适配最终状态（2026-11-13）

* 扬声器出声 ✓（TFA9890 / SEC_MI2S / SD0 / 48 kHz / S16）
* 路由已 `alsactl` 持久化，开机即生效，无需手动操作
* PipeWire（桌面应用）路径正常；音量由软件控制（bypass 模式无硬件音量控件）
* 关键改动清单：`qcom,sd-lines = <0>`（SD0 修正）、`dpcm_merged_format = 1`、
  MI2S master(`set_fmt(BP_FP)`) + LPASS IBIT 时钟、SEC_MI2S_TX 采集 BE
