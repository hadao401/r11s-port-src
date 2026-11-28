# OPPO R11s 扬声器适配（第二轮，2026-11-11）

第一轮的结论见 `SPEAKER-BRINGUP.md`：ADSP 固件缺失 + `msm8916-wcd-digital-codec`
的 MCLK 被 ADSP 拒绝（-22）。本轮把**声卡注册**这个硬骨头解决了，扬声器仍然
没有出声，但已经把可疑范围压到"DSP 输出内容"这一层。

当前刷在设备上的内核：`selfbuilt-723-audioF6-boot.img`
（md5 `47e08465ef2c21c22f82567169b04b0c`，无调试插桩）。

---

## 1. 已修好：`ASoC: failed to instantiate card -19` 的真正原因

### 现象

```
sdm660-oppo-r11s-snd sound: ASoC: failed to instantiate card -19
```

`-19` = `-ENODEV`，来自 `soc_probe_link_components()` → `soc_probe_component()`
的返回值；`sound/soc/soc-core.c` 里临时加的打印最终定位到：

```
[r11s] component probe failed: 15700000.remoteproc:glink-edge:apr:service@8:routing (-19)
```

也就是 `q6routing`（`qcom,q6adm-routing`）这个组件 probe 失败。

### 根因：路由表引用了别人还没注册的 widget

`sound/soc/qcom/qdsp6/q6routing.c` 的 `intercon[]` 一共 1216 条路由，其中：

* `Q6ROUTING_RX_DAPM_ROUTE(mix, s)` 每条展开 9 条，源 widget 是 **q6asm-dai** 的
  `MM_DL1..MM_DL8`；
* `Q6ROUTING_TX_DAPM_ROUTE(mix)` 每条展开 71 条，源 widget 是 **q6afe-dai** 的
  `PRI_MI2S_TX` / `SEC_MI2S_TX` / `QUIN_TDM_TX_n` / `WSA_CODEC_DMA_TX_n` … 共 71 个。

而 `q6routing` 在 machine driver 里是**每条 dai_link 的 platform 组件**
（`plat_compat = { "qcom,q6adm-routing" }`），`soc_probe_link_components()` 是
"按 rtd（dai_link）顺序，逐 link 把它的组件全部 probe 完，再进入下一条 link"，
所以无论 FE 先还是 BE 先，`q6routing` 总会在 `q6asm-dai` 或 `q6afe-dai`
其中一个还没 probe 的时候就加路由 → 那 584 条路由全部失败
（`ASoC: Failed to add route ...`）→ `snd_soc_dapm_add_routes()` 返回最后一个
错误 `-ENODEV` → 组件 probe 失败 → 整张卡 `-19`。

（先把 BE link 提到数组最前面试过：`QUIN_TDM_TX_1` 等 71 个 TX 源不报错了，
但 `MM_DL1..8`/`MM_UL1..8` 变成 584 条失败 ⇒ 单靠调 link 顺序不可能修好。）

### 修法

`sound/soc/qcom/qdsp6/q6routing.c` 给组件驱动加 probe 顺序：内核本来就提供
`snd_soc_component_driver.probe_order` 机制（`include/sound/soc-component.h`
的 `SND_SOC_COMP_ORDER_FIRST..LAST`）：

```c
static const struct snd_soc_component_driver msm_soc_routing_component = {
	.probe = msm_routing_probe,
	.name = DRV_NAME,
	.probe_order = SND_SOC_COMP_ORDER_LAST,
	...
```

`q6routing` 的路由表天然同时依赖 q6asm 和 q6afe 两边，所以"最后 probe"是
语义正确的做法，也不影响其它 qcom 平台（本来就是共享文件里应该有的约束）。

### 验证

```
$ cat /proc/asound/cards
 0 [oppor11s       ]: oppo-r11s - oppo-r11s
$ aplay -l
card 0: oppor11s [oppo-r11s], device 0: MultiMedia1 (*) []
```

`Failed to add route` 从 584 条 → **0 条**；`amixer -c 0 controls` 有 1145 个控件。

---

## 2. 已修好：ADSP 开机自动启动（`r11s-adsp.service`）

ADSP 的固件加载发生在内建驱动初始化阶段（约 3.4 s），那时 `/lib/firmware`
（真实根文件系统）还没挂上，`request_firmware("adsp.mdt")` 直接 `-ENOENT`，
之后 remoteproc 不会自动重试 ⇒ ADSP 离线 ⇒ `152c0000.audio-codec` 和声卡
全部停在 `deferred probe pending`。

设备上新增：

* `/usr/local/sbin/r11s-adsp-boot.sh` — 等 `/sys/class/remoteproc/remoteproc1`，
  `echo start` 直到 `running`，然后把 `152c0000.audio-codec` 和 `sound`
  写进 `/sys/bus/platform/drivers_probe` 重新触发延迟 probe。
* `/etc/systemd/system/r11s-adsp.service`（oneshot，`After=local-fs.target`、
  `Before=gdm.service`，已 `systemctl enable`）。

重启后自动：`remoteproc1 = running`，`/proc/asound/cards` 直接有卡。

固件实体在 `/usr/lib/firmware/modem/image/adsp.{mdt,b00..b19}`（23 个文件，
从 vfat 分区 `/dev/mmcblk1p64` 的 `image/` 目录拷出），`/lib/firmware/adsp.*`
是指向它的软链接（Debian merged-usr：`/lib` → `/usr/lib`）。

---

## 3. DPCM 链路验证通过（数据确实被 DSP 按实时速率消费）

用临时插桩（`selfbuilt-723-audioD1/E1/G1/G2`，都已回退）确认：

```
[r11s] FE hw_params: rate=48000 ch=2 period_bytes=24960 periods=4 buf_bytes=99840
qcom-q6afe aprsvc:service:4:4: [r11s] afe port start id=0x1002 ret=0        # SEC MI2S 端口起来了
q6routing ...: [r11s] stream_open: stream_id=1 fedai=0 port_id=18 rate=48000 ch=2 bits=16
               perf=0 copps=1 map_ret=249                                 # copp open + matrix map 成功
[r11s] asm event opcode=0x1008   # ASM_CLIENT_EVENT_CMD_RUN_DONE
[r11s] asm event opcode=0x1009   # ASM_CLIENT_EVENT_DATA_WRITE_DONE（成批返回）
```

要点：

* `map_ret` 是 `wait_event_timeout()` 的剩余 jiffies，**>0 就是成功**（不是错误码）。
* `q6adm_open()` 里 `q6afe_get_port_id()` 会把 DAI id `18` 换成硬件端口
  `0x1002`，所以 routing 传 18 是正确的。
* `DATA_WRITE_DONE` 是**攒批返回**的（4 个 buffer 在 ~0.6–0.9 s 后一起回来），
  导致 `aplay` 的 `snd_pcm_wait` 超时 → `write error: 输入/输出错误`（-EIO）。
  连续播放可以用 `--period-size=9600 --buffer-size=38400` 缓解，但仍会周期性 EIO。

辅助手段（设备端可用）：`echo "file sound/soc/qcom/qdsp6/* +p" > /sys/kernel/debug/dynamic_debug/control`
打开 q6 的动态调试。

---

## 4. 功放（TFA9890）状态：配置正确，但仍然没有声音

i2c：mainline 里是 bus 2 / 0x36（vendor 侧叫 `i2c_6`，`tfa98xx@36`）。

寄存器实测（注意 **字节序**：`i2cget ... w` 读到的 16 位值高低字节是反的，
真值 = 交换两个字节）：

| 寄存器 | 读回(raw) | 真值 | 含义 |
| --- | --- | --- | --- |
| 0x03 REVISION | 0x8000 | 0x0080 | **TFA9890** ✔ |
| 0x00 STATUS | 0x5d0a | 0x0a5d | bit0 PLLS=1（PLL 锁定，说明 BCLK/WS 到了） |
| 0x09 SYS_CTRL | 0x0882 | 0x8208 | PWDN=0、**AMPE=1**、DCA=0、CFE=0、AMPC=0 |
| 0x04 I2SREG | 0x0b88 | 0x880b | CHSA=0（bypass，取 I2S1 左声道）、I2SSR=8（48 kHz） |
| 0x01 BATTERYVOLTAGE | 0x1002 | 0x0210 | ≈4.2 V（DCDC follower，不升压） |
| 0x02 TEMPERATURE | 0x0001 | 0x0100 | ADC 正常 |

DAPM 通路全开：`HiFi Playback → AIFINL → Amp Input(Left) → AMPE(+POWER) → OUT`
（`/sys/kernel/debug/asoc/oppo-r11s/tfa989x.2-0036/dapm/*` 全是 `On`）。

CLK/DATA 引脚（`pinmux-pins` 显示已 mux 到 function `sec_mi2s`）：
`gpio24`、`gpio25`（clock-pins）、`gpio26`（data-pins）。

手工把 DCA（0x09 bit4）置 1 也试过（`i2cset ... 0x1882`）——没声音；
驱动自己的 `tfa989x_dsp_bypass()` 本来就是清掉 DCA/CFE/AMPC 走 follower
bypass 模式，所以 DCA 不是关键。

**结论**：功放已经"看起来全对"（时钟锁定、48 kHz 识别、bypass 左声道、8 Ω、
使能位正确）却不出声 ⇒ 剩下的可疑点不在功放配置，而在 DSP 送出来的音频内容
（ADM 矩阵增益 / 数据是否真在 SD0 上）。

---

## 5. 下一步（按可能性排序）

1. **ADM 矩阵增益/校准**：vendor 会下发 ACDB calibration（`ADM_CMD_*`），
   mainline 没有。若 ADM 矩阵默认增益是 0（mute），DSP 会"按实时速率消费数据
   但输出静音"——这与实测现象完全吻合。可以试着在
   `q6routing_stream_open()` 的 `q6adm_matrix_map()` 之后补一条
   `ADM_CMD_SET_MATRIX_GAIN`（0 dB），或查 msm-pcm-routing 里 map 之后还发了什么。
2. **数据线（SD 线）确认**：AFE 端口的 `channel_mode` 由 `cfg->sd_line_mask`
   决定（`q6afe.c:1566` 起，SD0/SD1/SD2/SD3、QUAD01/QUAD23）。如果本机功放接的是
   **SD1**，需要把 BE dai 换成 `SEC_MI2S_RX_SD1` 或把 `sd_line_mask` 改成 SD1，
   同时把 `gpio27` 也 mux 成 `sec_mi2s`。
3. **`DATA_WRITE_DONE` 攒批 → EIO**：这是 `q6asm-dai` 的 ack/write_done 配合问题，
   连着声音断续一起修（声音通了以后必须解决，否则 PulseAudio 播不连续）。
4. （备用）headphone 通路：AK4376/A 被 mainline `ak4375` 驱动拒绝，
   若扬声器路线确实卡死，可以作为另一条验证"ADSP→I2S"通路的出口。

---

## 6. 涉及的文件改动（内核）

| 文件 | 改动 |
| --- | --- |
| `sound/soc/qcom/qdsp6/q6routing.c` | `probe_order = SND_SOC_COMP_ORDER_LAST`（+ `#include <sound/soc-component.h>`） |
| `sound/soc/soc-core.c` | `soc_probe_link_components()` 失败时打印组件名（**诊断用，可保留**） |
| `sound/soc/qcom/sdm660-oppo-r11s.c` | 2 条 dai_link（FE `MultiMedia1` + BE `SEC_MI2S_RX`），按 compatible 绑定 |
| `sound/soc/codecs/msm8916-wcd-digital.c` | MCLK 失败降级为 warning（第一轮改动） |

设备端新增：`/usr/local/sbin/r11s-adsp-boot.sh`、`/etc/systemd/system/r11s-adsp.service`。

## 7. 这一轮的 boot 镜像清单（`wifi-port/`）

| 镜像 | 用途 |
| --- | --- |
| `selfbuilt-723-audioF6-boot.img` | **当前刷在设备上**：probe_order 修复，无插桩 |
| `selfbuilt-723-audioD1-boot.img` | 诊断：打印失败的组件名 |
| `selfbuilt-723-audioE1-boot.img` | 试过 BE link 提前（失败，已回退） |
| `selfbuilt-723-audioG1/G2-boot.img` | 插桩：afe port start / stream_open / ASM 事件 |

---

# 第三轮（2026-11-11 晚）：DSP 实时链路终于打通，卡在功放/扬声器归属

## 9. 已修复：DSP 只在"停止时"才吐出数据 → 真正实时

**现象**：播放/采集都能 open、hw_params、prepare、trigger 全部成功，DSP 也报告
`RUN_DONE`，但 `DATA_WRITE_DONE` / `DATA_READ_DONE` 事件**全部在停止的那一刻批量涌出**，
应用侧因此每 200 ms 就 `EIO`（`capture read timeout (DMA or IRQ trouble?)`）。

**根因（两个）**：

1. `q6afe` 的 I2S 端口默认 `ws_src = AFE_PORT_CONFIG_I2S_WS_SRC_EXTERNAL (0x0)`
   （"CPU is slave"）。`q6afe_i2s_port_prepare()` 只有在 `cfg->fmt` 里带
   `SND_SOC_DAIFMT_BP_FP` 时才置 `..._INTERNAL`。我们的 machine driver 从没调用过
   `snd_soc_dai_set_fmt()` → SoC 不驱动 WS/BCLK。
2. **MI2S 位时钟（LPASS IBIT）必须显式使能**，这一点和 mainline 其它 qcom 平台一致
   （见 `sound/soc/qcom/sc7280.c` / `sdm845.c` 的 startup 回调）：
   `snd_soc_dai_set_sysclk(cpu_dai, Q6AFE_LPASS_CLK_ID_SEC_MI2S_IBIT, 1536000, ...)`。
   不做这一步：AFE 端口"启动成功"但没有 BCLK，DMA 不走，DSP 把 buffer 全部积压到 EOS。

**修法**（`sound/soc/qcom/sdm660-oppo-r11s.c`，BE link 的 ops）：

```c
#define R11S_DAI_FMT (SND_SOC_DAIFMT_BP_FP | SND_SOC_DAIFMT_I2S | SND_SOC_DAIFMT_NB_NF)
#define R11S_MI2S_BCLK_RATE 1536000

static int r11s_spk_startup(struct snd_pcm_substream *substream)
{
	... snd_soc_dai_set_fmt(cpu_dai, R11S_DAI_FMT);
	... snd_soc_dai_set_sysclk(cpu_dai, Q6AFE_LPASS_CLK_ID_SEC_MI2S_IBIT,
				  R11S_MI2S_BCLK_RATE, SNDRV_PCM_STREAM_PLAYBACK);
}
static void r11s_spk_shutdown(...) { ...set_sysclk(..., 0, ...); }
```

**验证**：`aplay -d 2` 连续播 2 秒无 EIO；`DATA_WRITE_DONE` 变成**每个 period 一条**
（如 `67.585 / 67.925 / 68.265 / 68.605 …`，间隔 = period 340 ms）。
功放 `STATUS` 从 `0x5d0a` 变成 `0x5fd8`：`PLLS=1`（PLL 锁定）、`AMPS=1`（功放运行）。

## 10. 已修复：SEC MI2S 数据线是 SD1 不是 SD0

原厂 DTB（从 **`bootbak` 分区 `/dev/mmcblk1p22`** 提取的真实 vendor 镜像，
`dd` 出来 → 找 DTB magic → dtc 反编译，存为 `/tmp/vendor-orig.dts`）给出权威信息：

* `qcom,msm-dai-q6-mi2s-sec`: `qcom,msm-mi2s-rx-lines = <1>` —— vendor 驱动里这个值是
  **端口枚举**（`0=SD0, 1=SD1, 2=SD2, 3=SD3`，见 `msm-dai-q6-v2.c`），所以播放用 **SD1**；
* pinctrl：`sec_mi2s_active`=gpio24/25（时钟，output-high）、
  `sec_mi2s_sd0_active`=gpio26（**input-enable**）、`sec_mi2s_sd1_active`=gpio27（**output-high**）；
* `qcom,msm-mi2s-master = <0 1 0 0>` → **SEC MI2S 是 master**（印证第 9 条的 set_fmt）。

因此 DTS 里要写 `qcom,sd-lines = <1>`（mainline 的语义是"线索引列表"，和 vendor 不同），
并把 gpio27 也 mux 成 `sec_mi2s`。

## 11. 新增：采集通路（可用于验证/以后做麦克风）

machine driver 增加两条 link：FE `MultiMedia2`（capture）+ BE `SEC_MI2S_TX`
（SD0=gpio26，功放 I2S 输出回传），DTS 增加 `dai@19 { reg = <SECONDARY_MI2S_TX>; qcom,sd-lines = <0>; }`。
ASoC/DPCM 链路完全正常（`connected new DPCM Capture path MultiMedia2 Capture <- MI2S Capture`）。

注意 ALSA 的读写等待超时是 `max(100ms, buffer_size × 1.1)`（`sound/core/pcm_lib.c`
`wait_for_avail()`），DSP 首包慢于这个值时应用就报 EIO —— 调试时要用较大的 buffer。

## 12. 仍未解决：TFA9890 收到时钟和数据、自称运行中，但完全没有声音

播放中实测：`SYS_CTRL=0x0882`（PWDN=0、AMPE=1）、`I2SREG=0x0b88`
（I2SF=3、CHSA=0 bypass、I2SSR=8=48kHz）、`STATUS=0x5fd8`（PLLS=1、CLKS=1、AMPS=1）。
打开 DCDC 升压（`SYS_CTRL` bit4 DCA=1 → `0x8218`）也没有声音。

**重要线索：这颗 TFA9890 很可能根本不是 R11s 的扬声器功放。** 原厂 DTB 里那张生效的声卡
（`qcom,model = "sdm660-snd-card-mtp"`，`status = "okay"`）里：

* `asoc-codec-names = "msm-stub-codec.1", "msm-dig-codec", "analog-codec",
   "msm_sdw_codec", "msm-ext-disp-audio-codec-rx"` —— 只有 **PM660 内部 codec**；
* 带 `qcom,wsa-disable`；
* **没有 `oppo,speaker-pa` 属性**（vendor 机器驱动只有在该属性存在时才把
  `tfa98xx` 的 BE link 换进声卡，见 `sdm660-internal.c` 里 `oppo_speaker_type` 那段逻辑）
  → 原厂 Android 的声卡里**没有 TFA98xx**。

所以下一步应该转向 vendor 真正在用的输出路径：

1. **PM660 内部 codec**（`msm-dig-codec` + `analog-codec`，走 INT0 MI2S / PDM）——
   内核里 `CONFIG_SND_SOC_MSM8916_WCD_ANALOG/DIGITAL=y` 已有；需要补 machine link
   和 codec 侧的 MCLK/路由（第一轮已知 MCLK enable 返回 -22，驱动里已改成容忍）。
2. **WSA881x SoundWire 智能功放**（DTB 里有 4 个 `wsa881x@2017021x` 节点 +
   `qcom,spkr-sd-n-node` 扬声器使能脚）——但 `CONFIG_SND_SOC_WSA881X` 当前未编入，
   还要 SoundWire master，工作量较大。
3. 若确认真是 TFA9890 驱动扬声器，则需要 NXP 的 DSP 固件/容器（vendor 的
   tfa98xx-v6 驱动 + `tfa9890.cnt`），bypass 模式在这颗芯片上可能就不出声。

## 13. 本轮 boot 镜像

| 镜像 | 内容 |
| --- | --- |
| `selfbuilt-723-bclk-boot.img`（md5 `2a48c568…`）| **当前刷在设备上**：set_fmt(master) + MI2S IBIT 时钟 + SD1 + 采集通路，带调试打印 |
| `selfbuilt-723-cap-boot.img` | 上一版（只有采集通路，没有 MI2S 时钟） |
| `selfbuilt-723-master-boot.img` | 只有 set_fmt(master) |
| `selfbuilt-723-sd1-boot.img` | 只有 SD1 改动 |

---

# 第四轮（同日）：PM660 内部 codec 通路已搭好，卡在 DAPM/MUX 链

目标：按原厂声卡配置走 PM660 内部 codec（`msm-dig-codec` + `analog-codec`）。

## 14. 已接好并验证的部分

* **INT0 MI2S 在 mainline 里叫 `LPI_MI2S_RX_0`**：`q6afe.c` 里
  `[LPI_MI2S_RX_0] = { AFE_PORT_ID_INT0_MI2S_RX (0x102e), ... }`，
  DAI 名就是 `LPI_MI2S_RX_0`；DTS 需要 `dai@137 { reg = <LPI_MI2S_RX_0>; qcom,sd-lines = <0>; }`。
  位时钟用 `Q6AFE_LPASS_CLK_ID_INT0_MI2S_IBIT (0x10F)`。
* machine driver 新增 BE link `Internal Codec Playback`（cpu `LPI_MI2S_RX_0` →
  codec `msm8916_wcd_digital_i2s_rx1`，`no_pcm`），实测 DPCM 连接成功、`AFE port start id=0x102e` ✓。
* **模拟 codec 必须作为 aux device 挂上卡**，否则它的 widget 不在卡的 DAPM 图里，
  卡级路由会大面积失败：
  ```c
  static struct snd_soc_aux_dev r11s_aux_devs[] = {
	{ .dlc = COMP_CODEC(NULL, "pm8916_wcd_analog_pdm_rx") },
  };
  /* bind 时: r11s_aux_devs[0].dlc.of_node = <qcom,pm8916-wcd-analog-codec 节点> */
  ```
* **不要用 `snd_soc_of_parse_audio_routing(card, "audio-routing")`**：vendor DTS 里那份
  audio-routing 引用了本内核不存在的 widget（Headphone Jack / Mic Jack / ADC1…），
  解析失败后会让整张卡注册失败（`no soundcards`）。改成在 machine driver 里写一份精简的
  `card->dapm_widgets` + `card->dapm_routes`（数字↔模拟互联 + Speaker/Earpiece/Headphone
  OUTPUT），现在**路由失败 = 0**。

## 15. 仍差最后一步：数字 codec 的 MUX/MIXER 链

播放时 DAPM 仍全部 `Off`（`Digital AIF1 Playback: in 1 out 0`、
`Digital DEC1 MUX: in 0 out 0`、`SPK DAC/EAR: Off`）。已确认存在这些控件：
`Digital DEC1 MUX`、`Digital RX1 MIX1 INP1..3`、`Digital RX1 MIX2 INP1`、
`SPK DAC Switch`、`EAR_S`；手动把它们设成 `AIF1 / DEC1 / RX1 / on` 之后 DAPM 仍不上电。

数字 codec 的 DAPM 路由表（`msm8916_wcd_digital_audio_map`）里播放侧是
`{"I2S RX1", NULL, "AIF1 Playback"}` 等，需要按 vendor 的
`mixer_paths.xml`（Android 里的 mixer 配置）把整条
`AIF1 → I2S RXx → RXx MIX → PDM_RXx → 模拟 codec → SPK DAC/EAR` 的开关与 MUX 全部对出来，
并核对 mainline 这份 codec 驱动的 widget 命名/连线是否覆盖该路径。

## 16. 当前镜像

`selfbuilt-723-intcodec6-boot.img`（md5 `217f4570…`）——**当前刷在设备上**：
DSP 实时链路（MI2S IBIT 时钟 + master + SD1）+ 采集通路 + 内部 codec 链路/aux/卡级路由，
`/proc/asound/cards` 正常、路由失败 0、SEC MI2S 路径仍是实时节奏（无回归）。

---

# 决定性证据（同日，从原厂 /vendor 分区拿到 mixer_paths_17011.xml）

设备 `/dev/mmcblk1p67`（LABEL `vendor`）里有 `/vendor/etc/mixer_paths_17011.xml`
（本机型专属），已拷到 `/tmp/mp.xml`。它给出了 vendor 实际使用的音频路径：

## speaker
```xml
<path name="speaker">
    <ctl name="INT4_MI2S_RX Channels" value="Two" />
    <ctl name="RX4 MIX1 INP1" value="RX4" />
    <ctl name="RX5 MIX1 INP1" value="RX5" />
    <ctl name="COMP1 Switch" value="1" />
    <ctl name="SpkrLeft COMP Switch" value="1" />
    <ctl name="SpkrLeft BOOST Switch" value="1" />
    <ctl name="SpkrLeft VISENSE Switch" value="1" />
    <ctl name="SpkrLeft SWR DAC_Port Switch" value="1" />
    <ctl name="SpkrRight ..." ... />
</path>
<path name="speaker"><ctl name="mono Profile" value="MUSIC_48000" /></path>   <!-- 第二个 speaker path -->
```

**扬声器 = WSA881x 智能功放，走 SoundWire（SWR DAC_Port）+ INT4_MI2S_RX**，
音频链是 ADSP → INT4 MI2S → PM660 codec（SoundWire master）→ WSA881x → 喇叭。

## headphones
```xml
<path name="headphones">
    <ctl name="PRIM_MI2S_RX Channels" value="Two" />
    <ctl name="AK4376 PDN Control" value="On" />
    <ctl name="AK4376 BICK Output Frequency" value="2" />
    <ctl name="AK4376 BICK Frequency Select" value="48fs" />
    <ctl name="AK4376 HP-Amp Analog Volume" value="11" />
    <ctl name="AK4376 HPL Mixer LDACL" value="1" />
    <ctl name="AK4376 HPR Mixer RDACR" value="1" />
    <ctl name="AK4376 Digital Output VolumeL" value="18" />
    ...
    <ctl name="PRIM_MI2S_RX Format" value="S24_LE" />
</path>
```
耳机 = **AK4376 在 PRI MI2S 上**（S24_LE）。

## 结论
1. `mixer_paths_17011.xml` 里 **一次都没有出现 "tfa"** → **TFA9890 在本机型上完全没被使用**，
   之前围绕它的所有配置（SD1、DCDC boost、bypass 模式…）都是死路，可以放弃。
2. 扬声器必须走 **WSA881x(SoundWire)**；这需要 mainline 的 `wcd934x` 风格 codec（含 SoundWire
   master）+ `CONFIG_SND_SOC_WSA881X` + INT4 MI2S DAI + SoundWire 总线，属于大工程。
3. 想尽快听到声音，**耳机（AK4376 / PRI MI2S）是成本最低的**：`ak4375.c` 接受 AK4376/A 版本、
   加一条 PRI_MI2S_RX 的 BE link（`Q6AFE_LPASS_CLK_ID_PRI_MI2S_IBIT`）、DTS 里补 reset GPIO 76
   和 audio-vdd-enable GPIO 60（vendor DTS 里有）。
