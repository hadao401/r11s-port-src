# OPPO R11s 屏幕点亮记录（非原装屏）

工作树：`linux-sdm660-oppor11_s`（Linux 7.0.14）
产物：`boot-arch/boot6.img`

---

## 1. 上一版 boot5.img 为什么不亮：内核里根本没有显示链路

`boot5.img` 的 kernel 段与 `linux-sdm660-oppor11_s/arch/arm64/boot/Image.gz-dtb`
逐字节一致（sha256 `8ed751f0…`），说明它就是在 `linux-sdm660-oppor11_s` 里编的。
但当时那份 `.config` 是坏的：

| 问题 | 后果 |
|---|---|
| `CONFIG_DRM_MSM=m` | MSM/MDSS 显示驱动被编成模块 `msm.ko`，救援 initrd 与 rootfs 都不加载它 —— 解压后的 Image 里搜不到 `dsi_phy`/`dpu_crtc`/`mdp5`，只有 1 处零星命中（新旧对比：**1 → 163**） |
| `# CONFIG_DRM_PANEL_OPPO17011_SAMSUNG is not set` | 面板驱动没编进内核（面板相关字符串命中数 **0 → 12**） |
| `drivers/gpu/drm/panel/Makefile` 指向 `panel-oppo17011samsung_sofeg01_s_1080p_cmd.o` | 实际文件名是 `panel-oppo17011samsung-sofeg01-s.c`，文件名不匹配，即使打开配置也编不过 |
| `arch/arm64/boot/dts/qcom/sdm660-oppo-r11s.dts` 里有 **两个** `&mdss_dsi0` 覆盖块 | 两处 `panel@0` 互相覆盖，最终 compatible 变成 `mdss,oppo17011samsung-sofeg01-s`（第二块的），而无对应驱动 |

所以 boot5.img **插任何屏都不会亮**：bootloader（LK/ABL）把面板点亮之后，
mainline 内核从没碰过它，屏幕就停在那个状态 —— 也就是你看到的「只有背光是亮的」。

---

## 2. 这一版做了什么

### 2.1 一个内核，六个候选面板，运行时切换

新增 `drivers/gpu/drm/panel/panel-oppo-r11s-multi.c`（由 `gen_multipanel.py` 从
`linux-mdss-dsi-panel-driver-generator` 的产物自动生成，时序/初始化序列一字未改）。

候选来自原厂 4.4 设备树：

| 选择名 | 原厂节点 | 分辨率 | 物理尺寸 | 对应机型 |
|---|---|---|---|---|
| `sofeg01_s` | `oppo17011samsung sofeg01_s` | 1080×2160 | 68×136mm | **R11s 原厂屏** |
| `ams596w401` | `oppo17011samsung ams596w401` | 1080×2280 | 68×144mm | 17011 变体（version 串 `SOFEG01_S-QC01`） |
| `sofeg01_s_plus` | `oppo17021samsung sofeg01_s` | 1080×2160 | 73×146mm | R11s Plus |
| `s6e3fa3_16051` | `oppo16051samsung s6e3fa3` | 1080×1920 | — | R11 / R11t |
| `s6e3fa3_16118` | `oppo16118samsung s6e3fa3` | 1080×1920 | — | R11 |
| `jdi_r63452` | `oppo16103jdi r63452` | 1080×1920 | — | R11（JDI） |

选择顺序：设备树 `panel-name` → `auto` 时按面板 ID 自动匹配 → 退回第一个候选。

### 2.2 面板 ID 读取（识别未知屏的关键）

`prepare()` 里在上电、拉完 reset 之后，驱动会读一串 DCS 寄存器并把原始字节打进
dmesg（**LP 模式读一遍；如果全部失败，再用 HS 模式读一遍**；初始化完成后再读一遍）：

```
0x04 0x0a 0x0b 0x0c 0xa1 0xc0 0xd6 0xd7 0xda 0xdb 0xdc 0xe0
```

日志形如：

```
panel-oppo-r11s ...: [pre] dcs 0xda: 9c 80 00 | ...
```

这些字节就是判屏的一手证据，比一个个试驱动靠谱得多。

### 2.3 构建配置修正

```
CONFIG_DRM_MSM=y                    （原来是 =m）
CONFIG_DRM_PANEL_OPPO_R11S=y        （新符号，六个面板全内建）
CONFIG_REGULATOR_QCOM_OLEDB=y       （原来是 =m；这是显示供电链的关键，
                                      OLEDB regulator probe 不上就整条链 defer）
CONFIG_QCOM_WDT=y
# CONFIG_FRAMEBUFFER_CONSOLE_DEFERRED_TAKEOVER is not set
                                    （让 fbcon 尽早接管 console=tty0，
                                      一旦点亮就能在屏幕上直接看到内核日志）
```

为了让 `DRM_MSM` 能取到 `=y`，必须把它依赖的三个 =m 符号降成 `n`
（Kconfig 规则 `depends on QCOM_LLCC || QCOM_LLCC=n` 之类，=m 会把上限卡在 m）：
`QCOM_LLCC` / `QCOM_AOSS_QMP` / `QCOM_OCMEM` —— 三者都是 SDM845 级外设，R11s 用不到。

### 2.4 设备树修正

`arch/arm64/boot/dts/qcom/sdm660-oppo-r11s.dts`：删掉重复的第二个 `&mdss_dsi0` 块，
只留一个 `panel@0`：

```dts
panel@0 {
	compatible = "oppo,r11s-panel";
	reg = <0>;
	panel-name = "auto";        /* 或 sofeg01_s / ams596w401 / ... */
	orientation = <1>;          /* 180°，走标准 drm_panel orientation */
	reset-gpios = <&tlmm 53 GPIO_ACTIVE_LOW>;
	vddio-supply = <&vreg_l11a_1p8>;
	vdd-supply = <&vreg_l6b_3p0>;
	oledb-supply = <&pm660l_oledb>;
	pinctrl-0 = <&mdss_dsi_active &mdss_te_active>;
	pinctrl-1 = <&mdss_dsi_suspend &mdss_te_suspend>;
	pinctrl-names = "default", "sleep";
	port { panel_in: endpoint { remote-endpoint = <&mdss_dsi0_out>; }; };
};
```

两点说明：

* **`reset-gpios` 必须是 `GPIO_ACTIVE_LOW`**。原厂 reset 序列 `<1 5>, <0 2>, <1 12>`
  是**物理电平**（高 5ms → 低 2ms → 高 12ms）。驱动里 `set(0)/set(1)/set(0)`
  在 ACTIVE_LOW 下正好映射成 高/低/高；用 ACTIVE_HIGH 会变成反相，面板直接不响应。
* `rotation = <180>` 改成 `orientation = <1>`：mainline 的 DRM 面板核心不认
  `rotation`，只认标准 `orientation` 属性（`enum drm_panel_orientation`，1 = BOTTOM_UP）。

---

## 3. 上板验证

```bash
fastboot flash boot boot-arch/boot6.img
fastboot reboot
```

镜像信息：

* 文件：`boot-arch/boot6.img`，12,468,224 字节
  sha256 `8daa9aa03b60653753da2727e4296252df2184807715681c9264cb17cfb6388c`
* kernel 段 = `Image.gz` + 追加 DTB（与 boot5.img 完全相同的封装方式、相同的
  header 字段、相同的 cmdline、**ramdisk 逐字节不变**）
* DTB 身份字段与原来自举成功的一致：`model = "OPPO R11s"`、
  `qcom,board-id = <0x08 0x00 0x4273>`
* 解压后 Image 里显示链符号命中数 154（boot5.img 那份只有 1）

### 3.1 如果亮了

屏幕上会直接出现内核启动日志（`console=tty0` + fbcon 已改为立即接管）。
把它拍下来或者从 DSH 的 shell 里 `dmesg` 抓下来发我，重点看：

* `OPPO R11s multi-panel driver: 6 candidates, selected '…'`
* `[pre] dcs …` 那一串 ID 字节
* `auto: dcs 0x%02x == 0x%02x matches candidate '…'`（如果自动匹配上了）

如果图像上下颠倒 / 分辨率不对（例如实际是 2280 而 DTB 按 2160 扫描），
下一轮把 DTB 的 `panel-name` 定死成匹配的那个即可，模式随之一致。

### 3.2 如果没亮：在设备上直接换驱动（不用重刷）

```sh
cat /sys/class/r11s-panel/panel/panel          # 看当前用的哪个 + 候选列表
echo ams596w401     > /sys/class/r11s-panel/panel/panel
echo sofeg01_s_plus > /sys/class/r11s-panel/panel/panel
echo s6e3fa3_16051  > /sys/class/r11s-panel/panel/panel
echo s6e3fa3_16118  > /sys/class/r11s-panel/panel/panel
echo jdi_r63452     > /sys/class/r11s-panel/panel/panel
echo auto           > /sys/class/r11s-panel/panel/panel   # 回到 ID 自动匹配
```

每次写入都会：关掉旧面板 → 重拉 reset → 再打一遍 ID → 跑新面板的初始化序列。
每次都会往 dmesg 里写 `[switch] dcs …` 和新面板的上电结果。

> 注意：sysfs 切换**只换初始化序列，不换 DSI 时序**（时序要拆掉整套 modeset 才能改）。
> 用来判「这块屏对哪套初始化序列有反应」足够了；定案之后再把 `panel-name`
> 写进设备树、重新出镜像，让分辨率/porch 也对上。

### 3.3 定案后固化

```bash
./build_r11s_boot.sh ams596w401          # 把该候选写进 DTB 并重新打包
```
（只重编 DTB + 重打 boot 镜像，内核不再重编，几十秒。）

---

## 4. 改动的文件

| 文件 | 说明 |
|---|---|
| `linux-sdm660-oppor11_s/drivers/gpu/drm/panel/panel-oppo-r11s-multi.c` | **新增**，多面板合一驱动（自动生成） |
| `linux-sdm660-oppor11_s/drivers/gpu/drm/panel/Kconfig` | `DRM_PANEL_OPPO17011_SAMSUNG` → `DRM_PANEL_OPPO_R11S` |
| `linux-sdm660-oppor11_s/drivers/gpu/drm/panel/Makefile` | 修正指向不存在的文件名的错误条目 |
| `linux-sdm660-oppor11_s/arch/arm64/boot/dts/qcom/sdm660-oppo-r11s.dts` | 去掉重复 `&mdss_dsi0`，改用新驱动 + 正确极性/orientation |
| `linux-sdm660-oppor11_s/.config` | 显示链内建（见 2.3） |
| `gen_multipanel.py` | 生成上面那个驱动的脚本（面板数据全部从 generator 产物转录） |
| `pack_boot.py` | 打包 boot 镜像（复用 boot5.img 的 header/ramdisk/cmdline，只换 kernel 段） |
| `build_r11s_boot.sh` | 一键：编译 → 追加 DTB → 打包 |
| `boot-arch/config-boot5.backup` | boot5.img 那份坏配置的备份 |
| `boot-arch/boot6.img` | **产物** |

工具链：本机原有的 `aarch64-linux-gnu-gcc` 不在了，从 Debian 源里取了
`gcc-14-aarch64-linux-gnu 14.2.0-19cross1`（与 boot5 那次的 `14.2.0-19` 同版本）
等几个包，`dpkg -x` 解到 `/home/maoist/r11s/toolchain`，不需要 root。

---

## 5. 如果六个候选全都不亮

那就说明这块替换屏的驱动 IC 不在原厂支持列表里。下一步按这个顺序查：

1. **看 ID 字节**。上面 `[pre] dcs …` 那 12 个寄存器的返回值就是芯片自报家门，
   例如 `0xda/0xdb/0xdc` 三字节往往直接对应厂商标识和型号。
2. **拿排线丝印**（你说不方便拆机 —— 但如果哪天有机会，这是最快的定案方式）。
3. **看原厂 Android 下能不能亮**。如果能，那这块屏一定兼容 `sofeg01_s` 或
   `ams596w401` 之一（原厂 LK/内核只驱动这两个），问题就在我们的驱动细节上，
   而不是「屏不对」。
4. 如果原厂下也不亮或只亮背光，那就需要给它单独写一套初始化序列 ——
   用 `gen_multipanel.py` 往表里加一条即可，框架已经在了。

---

# 第二轮：boot7.img（诊断版）

## boot6.img 上板结果说明了什么

从你给的 dmesg 可以确定这些：

**已经通的：**
- `msm_dpu c901000.display-controller: bound c994000.dsi (ops dsi_ops)` —— DPU ↔ DSI 绑定成功
- `Console: switching to colour frame buffer device 135x135` —— fbcon 按 1080×2160 接管
- `msm_dpu ... [drm] fb0: msmdrmfb frame buffer device` —— 帧缓冲注册成功
- `qcom-oledb-regulator ...: OLEDB enabled @0xe000` —— 显示供电链起来了
- 面板驱动的 regulator / reset / 初始化序列全部无报错

也就是说**内核侧整条显示链路都认为自己是正常的**，但屏幕上没有画面。

**可疑的地方：**
- `pclk0_clk_src: rcg didn't update its configuration.`（两次）
  DSI 像素时钟的 RCG 更新握手超时。查过 `drivers/clk/clk.c:2445`，这个错误是被
  **静默丢弃**的（`core->ops->set_rate(...)` 的返回值没接），所以日志里看不到
  "Failed to set rate pixel clk"，但时钟到底有没有配对是存疑的。
- 所有 DCS 读回 `msm_dsi_host_cmd_rx:Invalid response cmd`。
  看代码这条路并不等于面板没回话：`dsi_cmd_dma_rx()` 无论面板是否应答都会返回
  >0，读回的是 RDBK_DATA 寄存器里的残留（6G 版本还会先清零）。

**另一个线索：** ABL/LK 传的 cmdline 里有
`mdss_mdp.panel=1:dsi:0:qcom,mdss_dsi_oppo17011samsung_sofeg01_s_1080p_cmd:...`
—— bootloader 自己选的就是 sofeg01_s 这个面板节点。如果 LK 是按面板 ID 探测出来的，
那这块屏就是 sofeg01_s 兼容的。

## boot7.img 增加了什么

1. **ID 读改成 1 字节的 short read**（msm 驱动只有这条路是干净的；4 字节走的是
   long read 路径）。并且改成：reset → 先读一次 → 发 `0x11`(exit sleep) 唤醒 →
   **再读一次**（关键，睡着的不一定有义务回话）→ 跑初始化序列 → 结束后再读一次。
2. **msm rx 原始字节 dump**：读失败时把 RDBK_DATA 的 16 字节打出来，看面板到底
   回了什么（哪怕全是 0 也是信息）。
3. **`/sys/class/r11s-panel/panel/dcs`** —— 原始 DCS 写。
4. **`/sys/class/r11s-panel/panel/dcs_hs`** —— 同上，但走 HS 高速链路发送。
   LP 命令走 escape clock，HS 走 DSI PLL；**`dcs` 有效而 `dcs_hs` 无效**，
   就把故障钉在 HS 数据通路（时钟/PHY）上，而不是面板。
5. **`/sys/class/r11s-panel/panel/dcs_read`** —— 先 `echo 0a > dcs_read`
   再 `cat dcs_read`，读一个寄存器，LP 失败自动用 HS 重试。

产物：`boot-arch/boot7.img`，sha256 `fa8da453dbbdc9929629d8760c07fabc61a17fe1d849bc399cfd47aa8644bfc2`

---

# 第三轮：boot8.img（DPU 推帧 + DCS 像素通路）

## boot7.img 上板结果说明了什么

**已经确证的：**

- `dcs_read 0x0a -> 0x9e`，而且 12 个寄存器**全部**返回 `0x9e`。
  `0x9e` 正是原厂设备树里 sofeg01_s 的 ESD 期望值
  （`qcom,mdss-dsi-panel-status-value = <0x9e>`）。
  所有寄存器返回同一个字节这件事本身值得警惕（说明返回值可能是面板的固定状态
  而不是寄存器内容），但**读通路是通的**。
- `echo "51 03 ff" > dcs` 让屏幕**明显变亮且保持**。
  这是重量级证据：**面板收到了 LP 的 DCS 命令并执行了**。
- 其余命令（`53 20`、`28`、`29`、`dcs_hs`）观察不到变化。
  其中 `28/29`（display off/on）观察不到是正常的 —— 屏幕上本来就是黑的/无内容；
  `dcs_hs` 观察不到也是正常的 —— 亮度已经被上一条 LP 命令设成最大值了。
  **所以那一轮并没有真正测到 HS 通路**，这是个测试设计失误。

**结论：面板活着、LP 命令通路通、初始化序列跑完无报错 —— 但屏幕上没有图像。**
既然 Android 下显示完全正常，面板本身和原厂初始化序列都是好的，
那么剩下的差异只可能在这三处之一：

1. **HS 高速链路**（像素/字节时钟、PHY 时序）—— LP 走 escape clock，
   和 HS 走的是完全不同的时钟，LP 通完全不能推出 HS 通。
   `pclk0_clk_src: rcg didn't update its configuration` 这个警告正落在这条路径上；
   而且查过 `drivers/clk/clk.c:2445`，这个错误是被**静默丢弃**的。
2. **DPU 的推帧**：命令模式下 DPU 要靠 tear-check（TE 信号）触发推帧。
   `dpu_encoder_phys_cmd_tearcheck_config()` 里有一处静默早退：
   `vsync_hz = dpu_kms_get_clk_rate(dpu_kms, "vsync")` 返回 0 就直接 return，
   **不配 tear-check，也就永远不会推帧**，而且只打一条编译期就被优化掉的
   DPU_DEBUG 日志。这完全符合"什么都没报错但就是没图像"。
3. 面板需要一个我们没发的状态（可能性最低，因为序列是 1:1 转录的）。

## boot8.img 增加了什么

1. **DPU tear-check 可见化**：
   - `R11s: cmd tearcheck vsync_hz=%lu vtotal=%u vrefresh=%u intf_te=%d`
   - `R11s: tearcheck SKIPPED - vsync clock reads 0, no frame will ever be pushed`
   - `R11s: tearcheck NOT SUPPORTED`
2. **DPU 推帧结果可见化**：`R11s: cmd commit_done #N ret=... rdptr_irq=...`
   （前 6 帧无条件打印，之后只在出错时打印）
3. **`testpat`：DCS 像素测试图案**。
   `echo "ff0000" > /sys/class/r11s-panel/panel/testpat` 会通过 `2A/2B/2C`
   把一条 1080×64 的纯色横条**直接写进面板显存**，走的是和亮度命令同一条
   命令通道（HS 发送）。这一条能三选一定位故障：

   | testpat 结果 | 结论 |
   |---|---|
   | 出现红条 | 面板能显示像素、HS 命令通路通 → 问题在 DPU 推帧（查 `R11s: cmd` 日志） |
   | 报错 | HS 通路不通 → 时钟/PHY 问题 |
   | 不报错但没条 | 面板不在能显示数据的状态 → 初始化序列/模式问题 |

产物：`boot-arch/boot8.img`，sha256 `00c76de41b51fe06aa221972c817e5208e2bdb542a70620c7d8c0ca5e583ea99`

---

# 第四轮：LCD 屏 + HS/LP 通路分离

## 关键新事实：这是一块 LCD，不是 AMOLED

这条信息把整件事的性质变了：这是一块**替代原厂 AMOLED 的第三方 LCD 模组**
（Android 下正常显示、能看到 OPPO logo，说明 LK 和 Android 用的那套
cmd-mode + sofeg01_s 序列对它是有效的）。

## boot8.img 上板结果

**已经排除的：**

- **时钟完全正确**（clk_summary 实证）：
  `pclk0_clk_src = 171557000`（正好等于模式算出来的 171.557 MHz）、
  `byte0_clk_src = 128667750`（= 171.557 × 24 / 4 / 8）、`mdp_clk = 300 MHz`、
  `vsync = 19.2 MHz`。**之前怀疑的 `pclk0_clk_src: rcg didn't update`
  是虚惊一场**，时钟其实是配对的了。
- **DPU 在推帧**：`vsync_hz=19200000`（不是 0，tear-check 没被跳过）、
  `commit_done #0..#5 ret=0` —— DPU 认为每帧都推成功。
- 读路径通（12/12 寄存器应答 0x9e）。

**唯一剩下的可疑点：**

| 通道 | 证据 | 结论 |
|---|---|---|
| LP（escape clock） | `51 00 00` 把背光调到最暗，**有效** | 通 |
| HS（DSI PLL 时钟） | 之后 `51 03 ff` 走 `dcs_hs`，**屏幕毫无反应** | 疑似不通 |

DPU 推帧走的正是 HS 通路 —— 如果 HS 不通，帧数据到不了面板，
屏幕就是"背光亮、无图像"。这与所有现象吻合。

不过这个结论有一个前提需要排除：如果面板其实是 8 位亮度，
`51 03 ff` 会被解释成亮度 3（几乎全暗），那"没反应"就是正常的，
不能推出 HS 不通。查了原厂代码
（`mdss_dsi_panel.c:458`），原厂对
`OPPO17011_SAMSUNG_SOFEG01_S_1080P_CMD_PANEL` **明确使用 1024 级
（16 位）DCS 背光**，所以 16 位是对的，HS 不通这个判断站得住。

## boot8 的两个问题（我的锅）

1. **`testpat` 全部失败，报 `-22`**：msm DSI 的命令 DMA 单包上限是 4 KB
   （`dsi_host.c:1328` `packet size is too big`），我用了 4093 字节的
   payload，加上 4 字节包头正好超了。已改成 3000 字节分块。
2. 因此**那一轮其实没有真正测到"像素能不能写进面板"**。

## boot9 / boot9v 增加了什么

`boot9.img`（cmd 模式，默认 `auto`）：
- testpat 分块修好（3000 B/包），**HS 失败自动整体回退到 LP 重发**，
  并打印最终走的是哪条路。
- 面板表新增 VIDEO 模式候选：`sofeg01_s_vid`、`ams596w401_vid`
  （同样的时序和初始化序列，但 DSI 链路按 video 模式驱动）。

`boot9v-video.img`：默认 `panel-name = "sofeg01_s_vid"`。

为什么值得试 video 模式：cmd↔video 会换掉 DPU 的编码器
（`dpu_encoder_phys_cmd` ↔ `dpu_encoder_phys_vid`），
后者是**连续不断把像素流出去**，完全不依赖 tear-check 和 GRAM 写入。
对一块"原本不是为这个 DSI 命令通道设计"的第三方 LCD 模组来说，
这是一条完全不同的数据通路。

产物：
- `boot-arch/boot9.img`，sha256 `7a09753a8b99cfaaedbf8c37e79a7ce6dcadf608d1945226e0d2a008cb55618f`
- `boot-arch/boot9v-video.img`，sha256 `4ee820baf663eb71ac7304a2c54e9ef804cc588d4f6a43f1420809c11b38177f`

---

# 第五轮：DSI 链路状态取证

## boot9 / boot9v 上板结果

**boot9（cmd 模式）**

- `echo "ff0000" > testpat` → 系统调用返回 **ETIMEDOUT (-110)**
  （分块已修好，3000 B/包不超 4K 限制，所以这次不是包大小问题）
- **紧接着 DPU 的每一帧都开始超时**：`commit_done #6` 之后
  `ret=-110` 一直持续（时间戳 35.8s 起，正好是执行 testpat 的时刻）。
  **DSI 命令引擎被写坏了，而且再也没恢复。**
- testpat 自己的日志被 `grep -E "R11s:"` 过滤掉了
  （那几条消息里没有 "R11s:" 前缀，是我的锅）。

**boot9v（video 模式）**

- `dmesg | grep -E "R11s:"` **完全为空** —— cmd 模式的 tearcheck/commit_done
  日志消失了，说明 DPU 确实换用了 video 编码器，**video 模式切换本身生效了**。
- testpat 同样 ETIMEDOUT。

## 这条证据链指向一个更根本的怀疑

之前"面板能收到 DCS 命令"的结论建立在两件事上：
① `51 03 ff` 让背光变亮（第 2 轮）；② `51 00 00` 让它变暗（第 3 轮）。

但 **boot8 上重做的 A/B/C 三条测试（含两条 LP）全部无反应**。
也就是说那两次"有反应"很可能是别的因素造成的
（比如第 2 轮里 `echo sofeg01_s > panel` 那次面板切换本身会重跑 reset + 初始化 +
重新拉满亮度），**不能作为"命令到达面板"的证据**。

于是另一种解释浮出来：**DSI 链路其实根本没在发数据。**

- 没有图像 ← 帧数据从来没送到面板
- 大块传输超时 ← DMA 完成中断不来（硬件根本没把数据移出去）
- **12 个寄存器全部返回 0x9e** ← 如果面板没应答，读回的应该是清零后的 0；
  但 `0x9e` 恰恰是 **LK 做 ESD 检查时读 0x0a 的期望值**
  （`qcom,mdss-dsi-panel-status-value = <0x9e>`）。
  **这很可能是 LK 留在 RDBK_DATA 寄存器里的残值**，被我们反复读出来。
  如果面板真的在应答，不同寄存器不可能返回同一个字节。

## boot10.img 增加的取证

1. `msm_dsi_host_power_on` 成功后打印
   `R11s: dsi0 powered on: CLK_STATUS=… STATUS0=… FIFO=…`
   —— **CLK_STATUS 的 bit0 就是 PLL_UNLOCKED**。
2. `dsi_cmd_dma_tx` 超时时（原本完全静默）打印
   `R11s: DSI CTRL=… STATUS0=… FIFO=… CLK_STATUS=… INTR=…`
3. testpat 分块从 3000 B 降到 **512 B**（小传输是已知能完成的）。

产物：`boot-arch/boot10.img`，
sha256 `f664be732aedf7ded4c1a69e1dab51bf4ceaac91ad1e085f9b96ad5b9fbbecc9`

---

# 第六轮：帧数据到不了面板 + DSI 内置测试图案

## boot10 上板结果（验证帧数据通路）

```sh
cat /dev/urandom > /dev/fb0     # 满屏噪点
dd if=/dev/zero  of=/dev/fb0    # 全黑
```
**两次都毫无变化。** 而且**极暗环境下屏幕偏白**。

**结论：帧数据完全没有送进面板的 GRAM。**
LCD 未初始化（GRAM 全 1）的默认显示就是全白，这与观察一致。
另外 `dmesg | grep -c dsi_err_worker` = **0** —— 开机没有任何 DSI 错误，
之前那些错误纯粹是我的 testpat 抢通道造成的。

## 更正：PLL 是锁上的

我上一轮说 "CLK_STATUS 的 bit0 是 PLL_UNLOCKED" **是错的**。
`dsi.xml.h:596`：`DSI_CLK_STATUS_PLL_UNLOCKED = 0x00010000`（bit 16）。
`CLK_STATUS=0x00000343` 的 bit16 = 0 → **PLL 已锁定**。

## 面板身份：一个"模拟 AMOLED 协议的桥接模组"

boot9v（video 模式）下的读数是有意义的：

```
0xda = 0xac   0xdb = 0x13   0xdc = 0x01      ← 面板 ID
0x0a/0x04/0x0b/0x0c/0xd6/0xd7/0xa1/0xc0/0xe0 = 0x9e   ← 全部同一个值
```

`0x9e` 正是原厂 ESD 检查的期望值。一块真正的三星 AMOLED 读
0x0B（address mode）、0x0C（pixel format）不可能都是 0x9e —— 那些寄存器
有标准语义。**这个模组只实现到刚好能满足原厂固件的程度**：ESD 回 0x9e、
ID 寄存器回自己的 `AC 13 01`，其余敷衍。这也解释了它为什么能在原厂
Android 下工作。

（cmd 模式下 12 个寄存器全读到 0x9e，是因为命令通道被 DPU 推帧占满，
CPU 读拿到的是脏数据；video 模式下命令通道空闲，读才是真的。）

## 原厂 vs mainline 的 DSI 触发配置差异

原厂 `dsi_host_v2.c:478`：

```c
	if (pinfo->te_sel) data |= BIT(31);
	data |= pinfo->mdp_trigger << 4;
	data |= pinfo->dma_trigger;
```
R11s 的 sofeg01_s 节点：`mdp-trigger="trigger_sw"`、`dma-trigger="trigger_sw"`、
`te-pin-select=<1>` → **原厂 `DSI_TRIG_CTRL = 0x80000044`**

mainline `dsi_host.c:858`：
`DSI_TRIG_CTRL_TE | MDP_TRIGGER(TRIGGER_NONE) | DMA_TRIGGER(TRIGGER_SW)`
→ **mainline `DSI_TRIG_CTRL = 0x80000004`**

**差别在 MDP trigger 域：原厂 = SW(4)，mainline = NONE(0)。**
（mainline 在其它 msm 命令模式面板上也是这么写的，所以还不能断定这就是根因，
先记下来作为候选。）

## boot11：把 DSI 内置测试图案生成器接出来

mainline 的 msm DSI 驱动里**已经实现了** DSI 控制器的内置测试图案生成器：

```c
void msm_dsi_host_test_pattern_en(struct mipi_dsi_host *host)   /* dsi_host.c:2678 */
void msm_dsi_manager_tpg_enable(void)                            /* dsi_manager.c:321 */
```

**但这两个函数在 mainline 里是死代码 —— 没有任何地方调用它们。**
命令模式下它会设好棋盘格图案并做一次 SW 触发，**完全绕过 DPU/MDP**，
图案由 DSI 控制器直接产生。

新增：

- `msm_dsi_host_test_pattern_dis()`（原函数只能开不能关）
- `/sys/class/r11s-panel/panel/tpg`：`echo 1 > tpg` 开，`echo 0 > tpg` 关

**这是目前判别力最强的一步：**

| tpg 结果 | 结论 |
|---|---|
| 出现棋盘格 | DSI 链路 + 面板本身都是好的 → 故障在 **DPU → DSI 的推帧路径**（去查 `DSI_TRIG_CTRL` 那个差异） |
| 依旧全白 | **连 DSI 控制器自己产生的图案都显示不出来** → 问题在面板初始化或链路配置，跟 DPU 无关 |

产物：
- `boot-arch/boot11.img`（cmd 模式），sha256 `c7d2cdefd48896be5b142b528a6d284c9de6144b3ac73bfa0bd9c477362c7ec7`
- `boot-arch/boot11-video.img`（video 模式，带同一个 tpg 开关），sha256 `0e72448d69253264f80c5707266b85f9fc30b62f7f96bc09815538d33e3a1eaf`

---

# 第七轮：DSI 控制器寄存器取证

## boot11 上板结果：tpg 也点不亮

`echo 1 > /sys/class/r11s-panel/panel/tpg`（cmd 和 video 模式都试了）
→ **屏幕毫无变化**。

**这是很强的一刀**：DSI 控制器自己产生的棋盘格图案都显示不出来，
说明**问题根本不在 DPU → DSI 的推帧路径上**。可疑范围收窄到：
DSI 控制器输出 → PHY → 面板显示引擎 这一段。

## 顺带查清的两件事

1. **原厂 Android 的 DTB 里也只有同样 6 个面板节点。**
   把 `boot-arch/Image.gz-dtb-android` 解出来，里面是一个 9 份 DTB 的 QCDT 表
   （3.2 MB），面板节点仍然是 sofeg01_s / ams596w401 / s6e3fa3 / jdi r63452
   这一套。也就是说**原厂 Android 用的就是 sofeg01_s 的 cmd 模式配置，
   而且它在这块屏上是能正常显示的** —— 这再次确认问题在我们的实现里，
   不在"选哪个面板"。

2. **mainline 和原厂在 `DSI_TRIG_CTRL` 上有实质差异**（前面已记）：
   原厂 `0x80000044`（MDP trigger = SW），mainline `0x80000004`（MDP trigger = NONE）。

## boot12：把 DSI 控制器实际寄存器状态读出来

到目前为止所有推断都是"驱动以为它配好了"。boot12 加上两个新接口：

- **`cat /sys/class/r11s-panel/panel/dsistate`** —— 把 DSI 控制器关键寄存器
  打到 dmesg：`ctrl / status0 / fifo / intr / clksts / clkctl / trig /
  cmdcfg0 / cmdcfg1 / cmddma / mdp2 / lanectl / laneswap / tpg / errmask`
  以及 `mode_flags / lanes / enabled / power_on`。
- **`echo N > /sys/class/r11s-panel/panel/trig`** —— **实时**改
  `DSI_TRIG_CTRL` 的 MDP trigger 域（0=NONE, 2=TE, 4=SW），不用重刷。
- `tpg` 开关现在会打印寄存器的**前后值**，确认写进去了没有。

产物：`boot-arch/boot12.img`，
sha256 `1a0cc974f9cd0b4c72ef7de61c90f8fb1b931911764557fc5786c5c91d35b402`

---

# 第八轮：DSI 根本没在发帧（决定性发现）

## boot12 的 `dsistate` 结果

```
ctrl=0x000001f5  ← ENABLE|CMD_MODE_EN|LANE0-3|CLK_EN   （和原厂一致）
status0=0x00000000          ← ★ 全部 BUSY 位都是 0
fifo=0x11111000
intr=0xaa20aa00  clksts=0x00002343（PLL 已锁定）  clkctl=0x0000023f
trig=0x80001004  cmdcfg0=0x00000008  cmdcfg1=0x00013c2c
cmddma=0x14000000  ← FROM_FRAME_BUFFER|LOW_POWER（和原厂一致）
mdp2=0x00010006    ← BURST_MODE 已置位（和原厂一致）
lanectl=0x00000000  laneswap=0x00000000
tpg=0x00000305     ← 测试图案生成器确实被使能了（bit0=1）
errmask=0x13ff3be0

R11s: DSI host mode_flags=0x412 lanes=4 enabled=1 power_on=1
```

**逐条和原厂对比，控制器配置完全一致**：CMD_MODE_EN 置位、四条 lane 使能、
`cmddma=0x14000000`、`mdp2` 的 BURST_MODE 置位、`cmdcfg1` 的
WR_MEM_START=0x2c、STREAM0_CTRL/TOTAL 的位域和偏移也都对得上、
`tpg` 的使能位确实置上了、PLL 锁定、D-PHY 时序和原厂只差 ±1 的舍入。

**唯一实质差异仍是 `trig` 的 MDP trigger 域：mainline=0(NONE)，原厂=4(SW)。**

## 决定性的一点：`status0 = 0`

`dsi.xml.h`：

```
DSI_STATUS0_CMD_MODE_ENGINE_BUSY   0x01
DSI_STATUS0_CMD_MODE_DMA_BUSY      0x02
DSI_STATUS0_CMD_MODE_MDP_BUSY      0x04
DSI_STATUS0_VIDEO_MODE_ENGINE_BUSY 0x08
DSI_STATUS0_DSI_BUSY               0x10
```

算一下：一帧 1080×2160×24 bit = 56 Mbit，4 lane × 1.029 Gbps = 4.12 Gbps，
单帧传输 **13.6 ms**，帧周期 16.7 ms —— **DSI 应该有约 80% 的时间是 busy**。

而这份 dump 是在系统跑了 38 秒、fbcon 正在刷新、DPU 一直报告
`commit_done ret=0` 的情况下取的，**status0 却是 0**。

> **DPU 的 `commit_done ret=0` 只是它自己的 pingpong rdptr 计数
> （`hw_vsync_mode=1`，用内部 vsync），并不代表数据真的交给了 DSI。
> 帧数据从来没有进过 DSI。**

这一条解释了全部现象：fb0 刷噪点没反应、DPU 推帧"成功"但屏幕全白、
面板保持未初始化（全白）状态。

## boot13.img：把这件事量化

`cat dsistate` 现在会采样 20000 次 STATUS0 并统计：

```
R11s: STATUS0 sampling over 20000 reads: dsi_busy=N cmd_mdp_busy=N cmd_dma_busy=N
```

真的在推帧的话，`cmd_mdp_busy` 应该在 15000+/20000。接近 0 就实锤了。

产物：`boot-arch/boot13.img`，
sha256 `43ee40484255a2cd867c51fc5346a3a169e65689376301221b74dfe30c9e0679`

---

# 第九轮：根因锁定 —— `DSI_TRIG_CTRL` 的 MDP trigger 域

## 实测结果

| `trig`（MDP trigger 域） | `dsi_busy` | `cmd_mdp_busy` | `cmd_dma_busy` |
|---|---|---|---|
| **0 = NONE（mainline 的值）** | 0 | **0** | 0 |
| 4 = SW（**原厂的值**） | 0 | **1223** | 0 |
| 2 = TE | 0 | **3760** | 0 |

**结论：`MDP_TRIGGER = TRIGGER_NONE` 时，MDP 的命令模式引擎一次都不运行 ——
帧数据从来没进过 DSI。** 改成原厂的 `TRIGGER_SW` 之后，MDP 立刻开始往 DSI 送数据。

这就是"DPU 报告每帧 commit_done ret=0，但一个像素都没到面板"的原因：
`commit_done` 只是 DPU 自己的 pingpong rdptr 计数（`hw_vsync_mode=1`，
用内部 vsync 生成），和数据有没有真的交给 DSI 毫无关系。

顺带一个好消息：`trig=2`（TE 触发）时 `cmd_mdp_busy=3760` —— **这说明面板
确实在输出 TE 信号**，也就是面板上电正常、时序在跑。它只是没拿到像素数据。

## 代码位置

`drivers/gpu/drm/msm/dsi/dsi_host.c:858`（`dsi_ctrl_enable`）：

```c
	data |= DSI_TRIG_CTRL_TE;
	data |= DSI_TRIG_CTRL_MDP_TRIGGER(TRIGGER_NONE);   /* ← mainline 的 bug */
	data |= DSI_TRIG_CTRL_DMA_TRIGGER(TRIGGER_SW);
```

原厂 `dsi_host_v2.c:478` 对应的是：

```c
	if (pinfo->te_sel) data |= BIT(31);
	data |= pinfo->mdp_trigger << 4;   /* R11s = trigger_sw = TRIGGER_SW */
	data |= pinfo->dma_trigger;
```

已改成 `DSI_TRIG_CTRL_MDP_TRIGGER(TRIGGER_SW)`。

产物：`boot-arch/boot14.img`，
sha256 `588f5f8331d421a7b22108bb9f862ff64e3fab7cd04ba56870889505f48c3c0e`

---

# 第十轮：帧已进 DSI，卡在 DSI 输出侧

## 实测

`trig` 改成 4（原厂值）之后：

```
R11s: STATUS0 sampling over 20000 reads: dsi_busy=0 cmd_mdp_busy=11721 cmd_dma_busy=0
```

**`cmd_mdp_busy=11721/20000 ≈ 59%`** —— 一帧 56 Mbit / 4.12 Gbps = 13.6 ms，
帧周期 16.7 ms，理论占空比约 81%。59% 已经是"确实在持续推帧"的量级
（对比 `trig=0` 时的 0）。**MDP → DSI 这一段通了。**

但屏幕毫无反应，连 fb0 刷噪点都没有。所以数据卡在
**DSI 控制器输出 → PHY → 面板** 这一段。

## 这一轮发现的两个新事实

1. **面板确实在输出 TE**：`trig=2`（TE 触发）时 `cmd_mdp_busy=3760`。
   如果面板不发 TE，这个数会是 0。
2. **`boot14` 里 `DSI_TRIG_CTRL` 已经固化为原厂值**，无需手动 `echo 4`。

## boot15.img

- `dsistate` 增加命令模式流配置的 dump：
  `stream0_ctrl / stream0_total`（并解出 word_count / VC / dtype / h / v）。
  这三个域如果不对，DSI 发出去的帧是畸形包，面板会直接丢弃。
- 新增 **`dsiwr`**：`echo "<reg_hex> <val_hex>" > dsiwr`，实时写任意 DSI 寄存器
  并打印回读值。现在不用再为每个猜测重刷一次镜像了。

产物：`boot-arch/boot15.img`

---

# 第十一轮：流配置正确，怀疑 init 序列本身

## boot15 结果

```
stream0_ctrl=0x0ca90039  → wordcount=3241(=1080*3+1) venv=0 dtype=0x39(DCS long write)
stream0_total=0x08700438 → h=1080 v=2160
```

**DSI 组装帧包的所有参数都完全正确。** 帧已经完整、正确地进入 DSI 并被发送。

`STATUS0 sampling`：开机静置时 `cmd_mdp_busy=0`（DPU 的 autorefresh，
没有画面变化就不推帧），fb0 写入/触发后升到 2192 —— 与"有变化才推帧"一致。
`dsiwr` 的三次实时写入（清 LOW_POWER、TRIG_CTRL=0x80000044、手动 SW 触发）
对屏幕都没有影响。

**结论：DSI → PHY → 面板这一段。而 DSI 侧已经全部验证正确。**

## 关键发现：原厂在 cont-splash 时**完全不发 init 序列**

`mdss_dsi.c:1692`：

```c
	if (!(ctrl_pdata->ctrl_state & CTRL_STATE_PANEL_INIT)) {
		if (!pdata->panel_info.dynamic_switch_pending) {
			ret = ctrl_pdata->on(pdata);      /* ← 发 on-command */
			...
		}
	}
	...
	ctrl_pdata->ctrl_state |= CTRL_STATE_PANEL_INIT;
```

而 `CTRL_STATE_PANEL_INIT` 在 `mdss_dsi_cont_splash_config()` 里被设置，
触发条件是 `cont_splash_enabled` —— 它是**运行时探测**的：

```c
	pinfo->cont_splash_enabled =
		ctrl_pdata->mdss_util->panel_intf_status(pinfo->pdest,
			MDSS_PANEL_INTF_DSI) ? true : false;
```

**也就是：只要 bootloader 已经把 DSI 接口点亮（面板已被初始化过），
原厂内核就只上电、标记"已初始化"，然后直接推帧 —— 一整套
`qcom,mdss-dsi-on-command` 根本不发。**

而我们的 mainline 驱动**无条件**把面板 reset 掉再灌一整套 AMOLED 厂商命令
（0xF0 5A 5A / 0xFC / 0xE8 / 0xB0 / 0xBC / 0xED / 0x51 …）。
这块模组对 0x04/0x0b/0x0c 一律返回 0x9e（不是真面板，只是桥接模组），
**那套 AMOLED 命令对它很可能是有害的。**

## boot16-raw.img：完全不碰面板，只推帧

新增候选 `raw`：

- reset GPIO 用 `GPIOD_ASIS` 申请 —— **连 probe 阶段都不动 reset 线**
- `prepare()` 只打开 regulator，**不 reset、不发任何 init 命令、不做 ID 读取**
- `unprepare()` 同样什么都不做
- 其余（DSI 配置、推帧、TE、流配置）全部照常

于是面板保持 bootloader 初始化后的状态（背光亮、TE 在跑），
只用我们的帧流覆盖它的显存。

产物：`boot-arch/boot16-raw.img`，
sha256 `d4d5a8119555f8987da1e9ce66f7f819c94c956a08f8ec7241687555c0d8cb40`

---

# 第十二轮：PHY 内部 LDO 电压 —— 原厂 0x3c vs mainline 0x1c

## `raw` 候选也没点亮

`boot16-raw.img`（完全不碰面板、不发任何 init 命令、连 reset 线都不动，
面板保持 bootloader 初始化后的状态）→ **屏幕仍然没有反应**。

所以问题不在"我们的 init 序列把面板打坏了"这条路上。

## 找到了原厂真正的 14nm PHY 代码

原厂的 14nm DSI PHY 不在 `mdss_dsi_phy_v3.c`（那是别的 PHY revision），
而在 **`drivers/clk/msm/mdss/mdss-dsi-pll-8996-util.c`** —— 关键证据：

```
mdss-dsi-pll-8996.h:24:  #define DSIPHY_CMN_LDO_CNTRL   0x004c
```
和 mainline 的 `REG_DSI_14nm_PHY_CMN_LDO_CNTRL = 0x4c` **是同一个寄存器**。

原厂的取值逻辑（`mdss-dsi-pll-8996-util.c:499`）：

```c
	pout->pll_txclk_en = 1;
	if (pll->revision == MSM8996_DSI_PLL_REVISION_2)
		pout->cmn_ldo_cntrl = 0x3c;      /* ← 14nm PHY */
	else
		pout->cmn_ldo_cntrl = 0x1c;
```

**14nm PHY（revision 2）→ 0x3c，无条件。**

而 mainline（`dsi_phy_14nm.c:961`）：

```c
	data = 0x1c;
	if (phy->usecase != MSM_DSI_PHY_STANDALONE)     /* ← 只有双 DSI 才加 */
		data |= DSI_14nm_PHY_CMN_LDO_CNTRL_VREG_CTRL(32);   /* +0x20 */
	writel(data, base + REG_DSI_14nm_PHY_CMN_LDO_CNTRL);
```

我们是单 DSI → `usecase == MSM_DSI_PHY_STANDALONE` → **mainline 写 0x1c**，
而原厂对同一颗 PHY 写 **0x3c**。差的就是 bit5（`VREG_CTRL` 域）。

**这条差异的性质非常重要**：这个 LDO 是 PHY 内部给**高速输出驱动**供电的。
LDO 电压低 0x20 档 → **HS 输出驱动推不动 DSI 线**，
而 LP（低功耗，走另一套弱驱动）照常工作 ——
**这正好解释"LP 命令/读取全部正常、HS 像素一帧都送不出去"这个从头到尾的现象。**

mainline 的条件是按 usecase 判断，原厂是按 PLL revision 判断 —— 两者不同源。

## 已修改

`dsi_phy_14nm.c`：无条件设置 `VREG_CTRL(32)` → **0x3c**。

同时加了 PHY 寄存器取证：

- `dsistate` 会打印 `PHY ldo_cntrl=0x… glbl=0x…`（可直接验证是否生效）
- 新增 **`phywr`**：`echo "<reg> <val>" > phywr`，实时读写 PHY 寄存器

产物：`boot-arch/boot17.img`，
sha256 `aa33c2921cd54f3e67cd42f9285f870d8c382dfb49f7bd5dd5f1b964cdcbc2a1`

---

# 第十三轮：LP→HS 时序 —— 原厂显式指定 vs mainline 自己算

## 排除掉的

- **PHY 内部 LDO**：已确认写入了原厂的 `0x3c`（`dsistate` 读出 `PHY ldo_cntrl=0x0000003c`），
  屏幕无变化 → 不是它。
- **VCO 频率**：mainline 的 `dsi_pll_14nm_clk_determine_rate` 会把 VCO 钳在
  `[min_pll_rate=1.3G, max_pll_rate=2.6G]`，所以 N1 只能取 2、VCO 落在 2.058 GHz，
  正好与 `byte0_clk_src=128667750` 自洽 → 不是它。

## 新发现：`DSI_CLKOUT_TIMING_CTRL`

原厂面板节点**显式指定**了 DSI 时钟出栈时序（`dsi_host_v2.c:493` 直接写进寄存器）：

```c
	data = pinfo->t_clk_post & 0x3f;  data <<= 8;
	data |= pinfo->t_clk_pre & 0x3f;
	MIPI_OUTP(ctrl_base + DSI_CLKOUT_TIMING_CTRL, data);
```

| | T_CLK_POST | T_CLK_PRE | 寄存器值 |
|---|---|---|---|
| 原厂 DT（`qcom,mdss-dsi-t-clk-post/pre`） | **0x20 = 32** | **0x34 = 52** | **0x2034** |
| mainline（`msm_dsi_dphy_timing_calc_v2` 算的） | **14** | **54** | **0x0e36** |

**`T_CLK_POST` 差 2.3 倍。** 这是 LP→HS 切换的时钟时序 —— 面板接收端锁定 HS 靠的就是它。
mainline 只按 bit rate 算，原厂是按面板逐颗标定。

各面板原厂值：

| 面板 | post | pre |
|---|---|---|
| sofeg01_s / sofeg01_s_plus | 0x20 | 0x34 |
| ams596w401 | 0x08 | 0x36 |
| s6e3fa3 (16051/16118) | 0x20 | 0x3e |
| jdi r63452 | 0x02 | 0x02 |

## 已修改

- 生成器从原厂 dtsi 抽出每颗面板的 `t-clk-post/pre`，写进驱动面板表。
- 新增 `msm_dsi_host_set_clkout_timing()`，在 `prepare()` 一开始
  （任何初始化动作之前，`raw` 模式也包含）把原厂值写进 `REG_DSI_CLKOUT_TIMING_CTRL`。
- 会打印
  `R11s: CLKOUT_TIMING_CTRL <- t_clk_post=0x20 t_clk_pre=0x34 (readback 0x00002034)`。

产物：`boot-arch/boot18.img`，
sha256 `b5015ef6db562bdfb6e5c5805046e90e8bac41ce9df3c99fae0580448f5c2256`

---

# 第十四轮：重做之前无效的两个测试

## `t-clk` 也不是（但修正保留）

`CLKOUT_TIMING_CTRL` 已确认能写进原厂值 `0x2034`（回读一致），屏幕无变化。
**这条修正保留** —— 它确实是原厂逐面板标定的正确值，之前的 `0x0e36` 是错的。

同时排除：
- **`DSI_CMD_DMA_CTRL_LOW_POWER`**：原厂的 `dsi_set_tx_power_mode()` 只在 CPU 命令
  收发前后翻转这一位（`dsi_host_v2.c:1019/1027`、`1364/1369`），
  和 mainline 的 `msm_dsi_host_xfer_prepare/restore` 完全一致。
  MDP 帧通路两侧都保持 LOW_POWER 置位 → 不是差异。

## 重要：之前两个测试都是无效的

`testpat`（DCS 直写显存）和 `tpg`（DSI 内置测试图案）**都是在
`MDP_TRIGGER=NONE` 的状态下做的** —— 那时整条命令模式 DMA 通路是废的：
- `testpat` 报 `-110` 超时（HS 和 LP 都超时）
- `tpg` 寄存器确实置位了（`tpg=0x305`）但屏幕没反应

**这两个结果都不能作为"面板不能显示"的证据**，它们很可能只是
`MDP_TRIGGER=NONE` 这个 bug 的表现。

现在 `trig=0x80001044`、`cmd_mdp_busy≈11721/20000`，通路是活的，
**这两个测试必须重做**。

---

# 第十五轮：CPU 命令通路被 MDP 占住 —— 测试位置错了

## 关键观测

```
dsi_cmds2buf_tx: cmd dma tx failed, type=0x39, data0=0x2c, len=520, ret=-110
dsi_cmds2buf_tx: cmd dma tx failed, type=0x39, data0=0x2a, len=12,  ret=-110
```

**连 12 字节的 `0x2a`（设置列地址）都超时。** 配合 `dsi_busy=0`、`cmd_dma_busy=0`
一直为 0，说明 **DSI 自己的命令 DMA（CPU 发起的通路）从来就不完成**。

而开机时 `prepare()` 里的 DCS 读取全部成功（面板返回了 ID）——
区别在于：**那时 MDP 还没开始推帧。**

结论：**CPU 命令通路和 MDP 帧通路共用 DSI 的命令引擎，
MDP 一旦持续推帧（`cmd_mdp_busy≈11721/20000`），CPU 的 DCS 写入就永远超时。**
之前的 `INTERLEAVE_OP_CONTENTION` 错误也是同一件事。

**所以之前所有 testpat / tpg 测试的位置都是错的** ——
它们都在 MDP 占着命令引擎的时候执行。

## boot19.img：把测试图案挪到 `prepare()` 里

新增设备树属性 `oppo,test-pattern-rgb = <0xff0000>;`：
`prepare()` 里跑完初始化序列之后、**在第一次 commit 启动 MDP 帧流之前**，
用 DCS `2A/2B/2C` 往面板 GRAM 写入一条 1080×64 的纯红横条。

这是整个启动过程中**唯一** CPU DCS 通路可用的时刻（已被开机时的 ID 读取证明）。

- 出现红条 → **面板能显示**，问题就只剩 MDP 帧内容那一段
- 不出现 → 面板根本收不下我们的数据，方向要转到面板侧

产物：`boot-arch/boot19.img`，
sha256 `119821fde22f216c007f0b9e00953b168cbd74a99ec65f224cf75c8e9033f1a8`

---

# 大修正：两个被误判的结论（boot39）

这一节纠正之前推断里的两个**错误结论**，它们都是靠不住的实验得出的。

## 1. `0x9e` 不是"模块乱答的固定值"，而是**正确的期望值**

之前的推断说："模块只对 `0xDA/DB/DC` 有反应，其它寄存器一律回 `0x9e`，
所以它多半是个根本不看 DCS 的 MIPI bridge。"

但厂商自己的设备树里就写着（`arch/arm64/boot/dts/17021/
dsi-panel-oppo17021samsung_sofeg01_1080p_cmd.dtsi`）：

```
qcom,mdss-dsi-panel-status-check-mode = "reg_read";
qcom,mdss-dsi-panel-status-command = [06 01 00 01 05 00 02 0A 08];
qcom,mdss-dsi-panel-status-value   = <0x9e>;     /* ← 期望值就是 0x9e */
```

**读 DCS `0x0A` 返回 `0x9e` 正是"面板健康"的定义。**
我们自己的驱动里也早就写了这条（`.id_reg = 0x0a, .id_val = 0x9e`）。

=> **面板是正常的 Samsung SOFEG01_S AMOLED，DCS 通路完全正常。**
"bridge 芯片 / 不看 DCS" 这条线应当彻底废弃。

同时确认 R11s 面板的关键事实（都来自厂商设备树）：

| 项 | 值 |
|---|---|
| 面板 | `oppo17021samsung sofeg01_s 1080p cmd mode dsi panel` |
| 类型 | **`dsi_cmd_mode`（命令模式，不是 video）** |
| 背光 | `bl_ctrl_dcs`，`bl-max-level = <1023>` → **DCS 0x51 就是发光亮度本身** |
| 复位 | `<1 5>, <0 2>, <1 12>`（物理电平） |
| TE | `te-pin-select = 1` + `te-using-te-pin` |
| 方向 | `panel-orientation = "180"` **是注释掉的** → 原生方向，不要转 180° |
| 初始化序列 | 与我们驱动里的 `sofeg01_s_init()` **逐字节一致** ✓ |

**关键点：这是 AMOLED。DCS `0x51` 不是背光 PWM，它就是发光强度。
`0x51 = 0` → 面板一点都不发光。**
厂商初始化序列结尾正是 `53 20` / `51 00 00` / `55 00` / `29`（亮度 0），
然后靠 backlight class 再抬上去 —— 和我们一样。
所以**只要 backlight 那一步没生效，一块完全正常的面板看起来就和死的一样**，
而且正好符合"屏幕非常黑、背光很暗、什么都不显示"的现象。

## 2. `testpat` 测试从来没有真正生效过 —— `0x2C` 用错了

`r11s_write_band()` 之前每一块 chunk 都发 `0x2C`（write_memory_start）。
**`0x2C` 会把面板 GRAM 的写指针复位到 `0x2A/0x2B` 窗口开头**，
所以每块都从头覆盖，最后面板里只剩下**最后一块**（512 字节 ≈ 屏幕的 0.4%）。

=> 之前"写了 207360 字节红条但什么都没出现"**不能说明面板不能显示**，
那次实验是无效的。

正确做法：第一块用 `0x2C`，之后全部用 `0x3C`（write_memory_continue）。
（厂商设备树里的 `te-v-sync-rd-ptr-irq-line = 0x2c` /
`te-v-sync-continue-lines = 0x3c`，落地到 DSI 上就是这两个命令码 —— 印证了这一点。）

boot39 里已修正，并且**整个扫描出图的调用也改成全屏**
（之前只写 64 行，还是 2160 行的 3%，再加上方向问题，很难注意到）。

## boot39.img 改了什么

1. `r11s_write_band()`：`0x2C` 只发一次，其余用 `0x3C`；chunk 提到 3072 字节。
2. `prepare()` 里初始化序列之后**立刻把亮度拉到最大**
   （`0x53 0x20` + `0x51 0x03FF`，16 位），不再依赖
   prepare/enable/backlight 的调用顺序。
3. 设备树回到 **`panel-name = "sofeg01_s"`（命令模式）** ——
   这才是厂商用的模式，boot36 之后的 video 模式只是实验。
4. `orientation = <0>`：厂商把 180° 注释掉了，我们之前写 1 是错的。
5. `oppo,test-pattern-rgb = <0xffffff>`：开机时**全屏刷白**。

## 怎么看结果

- **屏幕变亮 + 出现开机控制台文字** → 之前唯一的问题就是亮度，收工。
- **全屏纯白** → 面板/链路/初始化全部正常，只剩 DPU→DSI 的帧内容那一段。
- **依然全黑** → 面板侧确实没吃到数据，方向转回链路/初始化。

---

# 🎯 真正的根因：DMA 超时恢复把 DSI 打死了（boot41）

adb 通了之后，在设备上一读就露出来了。

## 证据链

`cat /sys/class/r11s-panel/panel/dsistate`：

```
R11s: DSI ctrl=0x000001f5 status0=0x00000000 fifo=0x11111300 intr=0xaa20aa00 clksts=0x00002343 clkctl=0x0000023f
R11s: DSI lanectl=0x00000000 laneswap=0x00000000 tpg=0x00000004 errmask=0x0x13ff3be0
R11s: DSI host mode_flags=0x12 lanes=4 enabled=1 power_on=1
R11s: STATUS0 sampling over 20000 reads: dsi_busy=0 cmd_mdp_busy=0 cmd_dma_busy=0
```

**`lanectl = 0x00000000`。**

而 `LANE_STATUS`（0xa4）的两次采样：

| 时刻 | 值 | 解码 |
|---|---|---|
| t=1.24s（初始化期间） | `0x00001f0f` | bit4=0 → `CLKLN_STOPSTATE=0`，**时钟 lane 在 HS** ✓ |
| t=7.93s（超时恢复之后） | `0x00001f1f` | bit4=1 → `CLKLN_STOPSTATE=1`，**时钟 lane 退回 LP，再也不动** ✗ |

## 因果链

1. boot39/40 的 `prepare()` 里跑全屏 DCS 测试图案（6.99 MB）
2. 第一个 HS 分块 `dsi_cmd_dma_tx()` **超时 -110**（日志：`test pattern HS write failed (-110), retrying over LP`）
3. 超时恢复路径执行：
   - `dsi_sw_reset()` → `DSI_RESET=1`，**整个 DSI 控制器软复位**
   - `dsi_write(msm_host, REG_DSI_LANE_CTRL, 0)` ← **把 `CLKLN_HS_FORCE_REQUEST` 抹掉**
4. 从此 `lanectl=0`，时钟 lane 回 LP。**DSI 再也发不出任何高速数据。**
5. DPU 照常推帧、`pp_tx_done_irq` 照常触发、`ctl trigger_start` 照常发生 ——
   **所以所有寄存器看起来都健康，屏幕却永远是黑的。**

**这就是之前二十多轮"寄存器全对但什么都不显示"的答案。**

## 为什么 video 模式看起来"更正常"

恢复路径里有 `if (MIPI_DSI_MODE_VIDEO) ... not resetting` ——
video 模式跳过 `dsi_sw_reset()`，所以 `lanectl` 保住了 `0x10000000`（boot38 实测就是
`0x10000000`）。command 模式不跳过，于是 `lanectl=0`（boot40 实测）。

## boot41 的修复

1. **`dsi_cmd_dma_tx()` 超时恢复不再写 `LANE_CTRL = 0`**，
   改成恢复 `msm_host->r11s_lane_ctrl`（在 `dsi_ctrl_config()` 里记下来的真实值）。
2. **设备树去掉开机 DCS 测试图案** —— 正是它触发了那次超时。
   需要测面板时用 sysfs 的 `testpat` 手动跑。
3. 保留 `dpu_hw_sspp_r11s_dump()`（boot40 加的）：它证明 SSPP 配置是正常的
   （`src0=0x2000`、`ystride0=0x1100=4352`、`src_size=1080x2160`、`fmt=0x000236ff`）。

产物：`boot-arch/boot41.img`，
sha256 `cbfd41ad4f9d8ac0af669126cef9f1fdd24f13de83ce49119456aaf4229c7e5a`

## 另外确认的事实

- 背光设备 `/sys/class/backlight/c994000.dsi.0/`：`brightness=1023`、`max=1023`、`actual=1023` ✓
- 供电全部正常：`vddio`(l11, 1.78V) / `vdd`(l6, 3.0V) / **`oledb` = 6400mV, use=1** ✓
- ABL 自己追加的 cmdline 里写着
  `mdss_mdp.panel=1:dsi:0:qcom,mdss_dsi_oppo17011samsung_sofeg01_s_1080p_cmd:config0:1:none`
  —— **厂商自己对这台机器用的就是 17011 的 sofeg01_s + command 模式**，和设备树完全对上。

## 屏幕亮度（2026-11-12 确认可用）

- 设备：`/sys/class/backlight/c994000.dsi.0`，type=raw，0–1023（16 位 DCS
  `SET_DISPLAY_BRIGHTNESS 0x51`，`panel-samsung-sofeg01-s.c:369` 实现，默认 512≈50%）
- 便捷命令：`brightness <0-100>`（`/usr/local/bin/brightness`，百分比读写）
- udev 已带 seat/systemd 标签 → GNOME/logind 可控，systemd-backlight 开机自动恢复上次亮度
- 已实测肉眼可见明暗变化（DCS 命令走 DSI LPM 到达面板）

## GNOME 滑块接驳（2026-11-12，纯软件方案）

**问题**：系统里有两个 backlight——真背光 `c994000.dsi.0`（DCS，max 1023）和
Jason 基板启用的 `pm660l_wled` 假背光（PWM 没接线，max 4095）。gsd 48.1 选择顺序
firmware→platform→raw、同为 raw 取 udev 枚举序（按 sysfs 路径排序）——wled 的
`800f000.spmi/…` 恒排在 `c994000.dsi` 前，滑块永远接到假设备上。

**运行时解绑 wled 不可行**：qcom-wled remove 路径有 bug（unbind 触发内核 oops，
"exited with irqs disabled"）。DTS 禁用（audioG4）刷入后黑屏（未定因，已刷回 G3
并回滚 DTS 改动）。

**最终方案**：背光桥接守护进程。gsd 写 wled → `bl-bridge`（python，0.15s 轮询）
按比例镜像到 DSI 背光。位置 `/usr/local/sbin/bl-bridge`，服务
`r11s-bl-bridge.service`（enabled）。wled 将来从设备树消失时进程自动闲置不报错。
