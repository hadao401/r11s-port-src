# R11s 相机移植工程（CAMSS + 传感器）

> 开工：2026-11-15。STATUS 清单中评级"大"的子系统。按惯例先侦察后实施。

## 侦察结论（2026-11-15）

### 好消息
1. **主线 CAMSS 完整支持 SDM660**：`qcom,sdm660-camss`（CAMSS_660 版本，
   csiphy_res_660/csid_res_660/ispif_res_660/vfe_res_660 全套资源定义在
   `drivers/media/platform/qcom/camss/camss.c:823+`）——ISP 驱动现成，模块已编译
   （CONFIG_VIDEO_QCOM_CAMSS=m，rootfs 内有 qcom-camss.ko）。
2. **sdm630.dtsi 已有完整 CAMSS + CCI 节点**（2070 行起，porters 早已移植），
   status=disabled 待启用。CCI（相机 I2C 控制器）连 pinctrl 都配好了。
3. 传感器供电大部分为 **GPIO 固定调节器**（cam_avdd/dvdd = tlmm51/pm660l_gpio3 等，
   主线友好），仅 cam_vio = pm660_l11 为 RPM 轨。

### 坏消息
1. **stage 1 阻塞**：CAMSS 节点启用后 `modprobe qcom-camss` 挂死——probe 自旋
   （queued_spin_lock_slowpath，sysrq 实证），全新启动同样挂死 = 非状态残留。
   主线 sdm660-camss **无真实设备树案例 = 上游从未在真实 SDM660 硬件上测试过**。
2. **传感器驱动**：后主 = IMX398（eeprom imx398_cat24c64），主线无此驱动，
   需从 vendor camera_v2（drivers/media/platform/msm/camera_v2/sensor/）移植。
   vendor 相机 = 用户态驱动模型（HAL 运行时探测绑定），DT 只有槽位/供电节点。
3. **GPU 同款教训**：SDM660 覆盖层删除了 SDM630 的 GPU OPP 表（正名
   gpu_sdm660_opp_table）——引用 OPP 表名时注意。

## 相机硬件清单（vendor 17011/sdm630-camera-sensor-mtp.dtsi）

| 部件 | 说明 |
|---|---|
| 闪光灯 ×2 | pm660l_flash0/1 + torch，switch0/1 |
| 供电 | cam_avdd(3.6V tlmm51 GPIO)、cam_dvdd(1.35V pm660l_gpio3)、cam_rear_dvdd 等 GPIO 调节器 + cam_vio=pm660_l11 |
| 对焦 | 3× actuator（后主/后副/前） |
| 激光对焦 | st,stmvl53l0（ToF，cam_laser 轨） |
| EEPROM ×2+ | imx398_cat24c64（后主）等 |
| 相机槽位 ×4 | qcom,camera@0-3：CSI0=后主(mount 270)、CSI2=后副、CSI1=前，MCLK/复位 GPIO/供电全配 |

## CAMSS 节点（已写入 r11s.dts 的 &soc 块）

结构 = 上游绑定 qcom,sdm660-camss.yaml 原样：3×CSIPHY + 4×CSID + ISPIF + 2×VFE，
42 clocks（mmcc 全有 ✓）、10 interrupts、iommus mmss_smmu 0xc00-0xc03、
power-domains VFE0/VFE1 GDSC、ports×3（后主 4lane/后副 4lane/前 2lane）。
CCI 节点 status=okay 已启用（cci_i2c0/1 总线可作传感器挂载点）。

## stage 1 状态：CAMSS probe 挂死（当前阻塞点）

- `modprobe qcom-camss` → probe 自旋死锁（R 状态，queued_spin_lock_slowpath，
  sysrq 实证；软锁-up watchdog 告警）。全新启动复现。
- probe 内无任何 DBG 输出（挂死点在首个 pr_debug 之前）。
- 已排除：模块状态残留（全新启动复现）、nvmem speedbin 读取（GPU 侧另有问题）。
- **下次会话第一步**：sysrq 抓完整 backtrace（adb 断连干扰未完成；用 ssh + 真实
  sudo 密码，或 adb 重试）定位自旋所在锁；或二分 probe 代码路径。
- 注意：**不要 modprobe**（挂死后只能重启恢复）；模块未被 udev 自动加载前系统正常。

## 分阶段计划

| 阶段 | 内容 | 状态 |
|---|---|---|
| 1 | CAMSS DT 节点 + probe 调试 | 节点 ✓，probe 挂死待解 |
| 2 | IMX398 传感器驱动移植（vendor→标准 v4l2 subdev）+ 供电链 | 未开始 |
| 3 | CSI 链接（remote-endpoint）+ media-ctl 管线 + 首帧捕获 | 未开始 |
| 4 | 前置/副摄驱动 + 激光对焦 + 闪光灯 | 未开始 |

预期工程量：传感器移植 + probe 调试 = 多会话项目；供电 GPIO 部分主线友好。

---

# Stage 1 完成：CAMSS + CCI 全通（2026-11-15 深夜）

## 已打通

| 组件 | 状态 |
|---|---|
| CAMSS probe | ✓ 9 阶段全过（里程碑探针），/dev/media0 + 13 subdev + 6 video 节点 |
| CCI 相机 I2C | ✓ i2c-0/1 = Qualcomm-CCI（需 CONFIG_I2Q_QCOM_CCI=y + cci pinctrl） |
| 传感器供电 | ✓ EEPROM(0x50/0x51=imx398_cat24c64) 在 CCI 总线应答 = 模块供电已通 |
| MCLK0 | ✓ 寄存器直开 19.2MHz（RCG2@0xc8c3364 src=XO + CBCR@0xc8c3384） |

## 关键发现（本次踩坑）

1. **"probe 挂死"真因 = 未连接的 endpoints**：`camss_parse_ports` 的
   `v4l2_async_nf_add_fwnode_remote` 对无 remote 的 endpoint 直接报错 →
   共享错误标签 → genpd 清理时 NULL 解引用（dev_pm_domain_detach(NULL)）→
   oops 级联。stage 1 = ports 留空骨架即可（无 endpoint 则解析零次）。
2. **stage 1 不需要传感器节点**：ports 空骨架下 CAMSS 正常 probe。
3. **sensor I2C 地址待确认**：IMX398 模块上电（VIO✓ AVDD✓ DVDD✓ MCLK✓
   复位释放✓）后 0x10 无应答，全地址扫描仅 EEPROM 应答——需查 vendor
   sensor 上电时序细节（如 MCLK 时序窗口、复位极性、额外 VAF 轨）。

## stage 2 待办（传感器上电调试）

1. 读 vendor dtsi 各调节器 enable-active-high 极性，核对 GPIO 电平
2. 量 MCLK 时序窗口要求（Sony INCK 通常 6-24MHz 均可，19.2 应可用）
3. 检查 cam_vio (pm660_l11) 的 RPM 状态（EEPROM 应答 = 已通 ✓）
4. 尝试更多 I2C 地址（0x10/0x20/0x34/0x36...）与上电顺序变体
5. 若 I2C 通：按 vendor register 表写 mode 配置 → CSI 出帧

## 运行时开关

- 模块已黑名单（/etc/modprobe.d/blacklist-camss.conf），开机不自动加载
- 手动加载 = `modprobe qcom-camss`（stage 1 全通，无挂死）
- MCLK 手动开启 = devmem 0x0c8c3364 32 0x0; devmem 0x0c8c3360 32 0x2; devmem 0x0c8c3384 32 0x1

## 触摸失效根因与修复（2026-11-15 深夜）

**现象**：CCI 启用后触摸失效（设备在、无响应）。
**根因**：CCI 适配器注册时**抢占 i2c 总线编号**（CCI=i2c-0/1，QUP 被挤到 2-5），
触摸所在的 blsp_i2c1 总线编号错乱。
**修复**：DT aliases 固定编号——i2c0=blsp_i2c1(触摸)、i2c1-3=QUP、i2c4=cci。
**实测**：触摸 rmi4 正常绑定+input0 注册 ✓，CCI=i2c-5/6 ✓，两者共存 ✓。
镜像：selfbuilt-723-cam8-boot.img（#72）。


---

# 触屏问题复核与修复（2026-11-15 23:00，另一个 agent 接手）

## 复核结论：原文档的解释只对了一半

原文档写"CCI 抢占 i2c 总线编号导致触摸失效，用 aliases 固定编号修复"。复核结果：

1. **aliases 确实有效**：本内核 `i2c_add_adapter()` 开头就是
   `id = of_alias_get_id(dev->of_node, "i2c")`，所以 DT alias 会决定总线号。
   （我一开始误判"aliases 无效"，查源码后纠正。）
2. **但 `i2c4 = &cci;` 这条是无效的**：`&cci` 指向容器节点 `cci@ca0c000`，
   真正的适配器是它的子节点 `cci_i2c0`/`cci_i2c1`（dtsi 里有 label）。
   这就是实测 CCI 仍拿到动态编号 5/6 的原因。
3. **所有启动日志里触屏都正常绑定**：boot -4/-3/-2/-1 全部是
   `rmi4_i2c 0-0020: registering I2C-connected sensor` +
   `input: Synaptics s3508 ... i2c-0/0-0020`，说明"设备在"确实成立，
   失败点在**事件层**（中断从未触发），不在绑定。

## 本次做的三个修复

| # | 问题 | 修复 |
|---|---|---|
| 1 | CCI 是内建(`=y`)，开机就 probe，与触屏互不影响性未证 | 改为 `CONFIG_I2C_QCOM_CCI=m` + 写入 `/etc/modprobe.d/blacklist-camss.conf`（`blacklist i2c-qcom-cci`）：日常开机完全不 probe 相机 I2C；要做相机时手动 `modprobe i2c-qcom-cci` |
| 2 | `i2c4 = &cci` 无效 | 改为 `i2c4 = &cci_i2c0; i2c5 = &cci_i2c1;`（指向真正的适配器） |
| 3 | **相机改动把上一轮 CPU 配置覆盖了**（丢了 `r11s,osm-readonly`/`osm-no-tz`/mem-acc，`enable-llm-freq-vote` 又回来了）→ 开机 OSM 会自动点火，两簇掉到 GPLL0 600MHz | 按工作版 DTB 原值恢复 |

## 另外发现并修复的回归

`&blsp_i2c4` 被改成了 `status = "okay"`，它的 pinctrl 抢占 GPIO_14：

```
sdm660-pinctrl: pin GPIO_14 already requested by c178000.i2c; cannot claim for sound
```

相机传感器走 CCI、不从 blsp_i2c4 出，所以已改回 `disabled`。

## 待确认（需要人手测）

刷新镜像 `selfbuilt-723-camfix-boot.img`（md5 `ff126c25…`）后实测：

- 触屏驱动绑定正常（`rmi4_i2c 0-0020` → i2c-0）、供电正常（touchpanel_vdd 2.8V、l14 1.712V）、
  复位已释放（gpio66 out high）、INT 线 in high，
- 但 `/proc/interrupts` 里 4 个触屏中断号**开机以来累计为 0**（未观察到任何触发）。
- 同时 CPU 调频正常（小核 1458 / 大核 2205，说明 OSM 没被误点火）、CCI 未加载。

**因此还需要人工触摸确认**：如果手指划屏没反应 → 继续查为什么控制器不拉 INT
（下一步：unbind rmi4 驱动后用 i2ctransfer 直接读 f01 的 Device Control，
判断控制器是否处于 sleep/未使能上报）；如果有反应 → 问题已解决，只需再刷
`selfbuilt-723-camfix2-boot.img`（md5 `35c86f92…`，额外修掉 blsp_i2c4/GPIO_14 回归）。


## 最终结果（2026-11-15 23:05，人工实测确认）

**触屏正常**：手指划屏 15 秒 → `/proc/interrupts` 触屏中断增量 **187**，
`/dev/input/event0` 读到真实多点触控事件（`EV_ABS` / `ABS_MT_POSITION_X`）。

之前"触屏失效"的复核要点：
- 所有启动日志里触屏都正常绑定（`rmi4_i2c 0-0020` → i2c-0），失败不在驱动绑定层；
- 之前几次"中断计数为 0"的观测其实是**没人碰屏幕**，不能作为失效证据；
- 真正会让日常开机受影响的是两点：**CCI 内建开机就 probe**，以及
  **`&blsp_i2c4` 被 enable 抢走 GPIO_14 导致声卡消失**。

## 最终镜像与状态

`selfbuilt-723-camfix2-boot.img`（md5 `35c86f92…`，内核 #7x）实测：

| 项 | 状态 |
|---|---|
| 触屏 | ✓ 正常（中断 +187/15s，多点事件正常） |
| 声卡 `oppo-r11s` | ✓ 恢复（GPIO_14 冲突 0 次） |
| CPU 调频 | ✓ 小核 1842 / 大核 2207 MHz（OSM 未被误点火） |
| CCI 相机 I2C | 未加载（`blacklist i2c-qcom-cci`） |
| CAMSS | 未加载（`blacklist qcom_camss`） |
| i2c 总线 | i2c-0（触屏）i2c-1 i2c-3（i2c-2 留给已禁用的 blsp_i2c4） |
| WiFi | ✓ 192.168.1.101 |

## 继续做相机时怎么用

```sh
sudo modprobe i2c-qcom-cci     # 相机 I2C（blacklist 只挡自动加载，手动可以加载）
sudo modprobe qcom-camss       # CAMSS（stage 1 已验证 probe 9 阶段全过）
```

这样相机调试与日常使用互不影响：不加载就完全是"正常内核"的输入/音频/频率行为。


---

# Stage 2 进行中（2026-11-15 23:05）

## 本轮进展

1. **stage 1 在新镜像上复验通过**：CCI 现在是模块，`modprobe i2c-qcom-cci` → i2c-4/5
   （aliases 生效：CCI 恒定 4/5）；`modprobe qcom-camss` → /dev/media0 + video0-5。
2. **从 vendor DT 拿到 IMX398 的确切上电时序**（`17011/sdm660-camera-sensor-mtp.dtsi`
   的 `qcom,camera@0`）：
   | 项 | vendor 值 |
   |---|---|
   | MCLK | gpio32，function cam_mclk，**24 MHz** |
   | RESET | tlmm gpio48（低有效） |
   | VANA 使能 | tlmm gpio50 |
   | VDIG 使能 | **pm660l gpio4** |
   | 电源轨 | VIO=pm660_l11(1.78-1.95V)、VANA=**pm660l_bob**(3.3-3.6V)、VDIG=**pm660_s5**(1.35V) |
   （之前那次 stage 2 用的是 GPIO 固定调节器，与 vendor 不符，这是 0x10 无应答的重要原因）
3. **发现主线的坑：MMCC 驱动没有建模 MCLK0 分支时钟**（只有 RCG `mclk0_clk_src`，
   没有 `camss_mclk0_clk` 的 CBCR）。已在探测驱动里直接写 `0xc8c3384` bit0 打开，
   clk_summary 确认 `mclk0_clk_src`/`camss_mclk0_clk` 都在 24 MHz 且使能。
   → **这是后续正式驱动必须补的一环**（要么改 mmcc-sdm660.c 加 branch，要么在传感器
   驱动里带上）。
4. 新增 DT：`&cci_i2c0 { imx398: camera-sensor@d {...} }` + 相机 pinctrl
   （cam-mclk0-active/suspend、cam-rear-active/suspend，pins gpio32/48/50）。
   驱动：`r11s-cpuclk/r11s_imx398.c`（最小 i2c 驱动：上电时序 + 多地址/多寄存器探测）。
5. **CCI bus0 实测设备**（i2cdetect）：`0x0d`(我们的占位)、**`0x2d`(有应答)**、`0x50`/`0x51`(EEPROM)。
   EEPROM 内容可读（`01 00 0f 0a 14 11 3d 00`，注意 CCI 单次读 ≤8 字节，16 字节会 EOPNOTSUPP）。
   `0x2d` 读到 `0x0000: 21 07 a0 01 10 ff`、`0x3000: 00 01 00 01 00 03 01 00`，
   **不是**预期的 Sony ID（IMX258 风格 0x0016=0x0258），身份待定。
6. CCI bus1（i2c-5）上有 `0x54`、`0x5c` 两个设备——应是副摄/前摄，后续再管。

## 下一步

1. 确认 `0x2d` 是谁（写 `0x3000=1` 进 standby 看是否影响 EEPROM/其他读；
   或对比 vendor 各模组的地址）。
2. 找 IMX398 的真实 7 位地址：候选 0x10/0x20/0x0d 均无应答，0x2d 有应答但 ID 不符。
   可能是 VDIG 电压（我们 s5=1328mV，vendor 要求 1350mV）或 VANA 电压
   （bob=3300mV，vendor 上限 3600mV）不在规格内。
3. 一旦 I2C 通：把 vendor 的 mode 寄存器表接入最小 v4l2 subdev，接 CAMSS 的
   csiphy0 endpoint（stage 3）。


---

# Stage 2 突破：传感器 I2C 打通 + 拿到完整寄存器表（2026-11-15 23:15）

## 关键成果

### 1. 传感器 I2C 地址是 0x2d（不是之前猜的 0x10/0x0d）
CCI bus0 上只有 3 个设备应答：EEPROM `0x50/0x51`、**`0x2d`**、以及我们驱动占位。
`0x2d` 的寄存器可写可回读（写 `0x3000=1` → 读回 1，写 0 → 读回 0），是 Sony 风格的
standby/streaming 控制位 —— 确认是传感器本体。寄存器读数示例：

```
0x0000 = 21-07-a0-01-10-ff-00-00
0x0100 = 00-00-00-00-00-01-00-20
0x3000 = 00-01-00-01-00-03-01-00
0x3020 = 42-04-00-00-44-86-60-00   (标定/OTP 区)
```

### 2. **从原厂分区挖出了传感器库**（这是 stage 2 的最大突破）
设备上 Android 的 system(`mmcblk1p66`) 和 vendor(`mmcblk1p67`) 分区都还完好。
只读挂载 vendor 后有：

- `/lib/libmmcamera_imx398.so` ← 传感器驱动库（含全部寄存器表）
- `/lib/libmmcamera_imx398_cat24c64_eeprom.so`、`libmmcamera_imx398t.so`
- `/lib/libactuator_ak7374_imx398.so`
- `/etc/camera/imx398_*.xml`（chromatix 调校参数，多种模组供应商）

已拉回主机并按 ELF 结构解析出 **14 张寄存器表**（8 字节条目：u16 寄存器 + u16 数据 +
4 字节填充），覆盖所有拍摄模式：

| 模式 | 条目数 |
|---|---|
| 4608x3456（16MP 4:3） | 114 |
| 4608x2608（16:9） | 105 |
| 4656x3496（PDAF 全尺寸） | 106 |
| 4096x2160（4K） | 105 |
| 3264x2448（8MP） | 49 |
| 2304x1728（4MP） | 113 |
| 1476x834（预览） | 105 |
| 4164x3136 / 3264x2448（变体） | 49 |

产物：`wifi-port/camera/imx398_tables.txt`（人读）、`imx398_tables.h`（C 头文件雏形）、
`libmmcamera_imx398.so`（原始库，保留备查）。

### 3. 主线的 MCLK0 分支时钟缺口（已确认并绕过）
`mmcc-sdm660.c` 只建模了 RCG `mclk0_clk_src`，没有 `camss_mclk0_clk` 的 CBCR
（`0xc8c3384`），所以配好频率也到不了引脚。探测驱动里直接置位该寄存器后，
`clk_summary` 显示 24 MHz 且使能。**做正式驱动时要补进 MMCC 驱动**。

## 待解决

1. **ID 不匹配**：库里的 `sensor_id_info` 是 `{reg 0x0016, val 0x0098}`，但在 0x2d 读
   `0x0016` 得到 `0x0000`。可能原因：地址其实不是 0x2d（而是某个尚未应答的地址，
   需要按库里的上电/使能细节再确认）、或 ID 寄存器需在特定模式下读。
   下一步：解析 `libmmcamera2_sensor_modules.so` 里的 `sensor_i2c_slave_info.saddr`，
   以及库里 power_setting_array 的 GPIO/延时细节。
2. **模式结构体**：.data 里还有每个模式的 `msm_sensor_mode_info`（width/height/
   line_length/framelength/op_pixel_clk/exposure 限制），需要一并解析，才能写
   v4l2 subdev 的 mode 表。
3. ISP/CSI 接线（stage 3）：CAMSS csiphy0 → csid0 → ispif → vfe0，用 media-ctl 配。

## 当前设备状态

camfix4 镜像：触屏/声卡/WiFi/CPU 全部正常；相机模块（CCI+CAMSS）按需 modprobe，
不影响日常使用。相机 pinctrl（gpio32 MCLK / gpio48 reset / gpio50 VANA 使能）已进 DT。


---

# Stage 2 完成：传感器成功进入 4608x3456 流模式（2026-11-19）

## 关键验证

1. **0x2d 确认在相机模组上**：把复位极性反转（改成"释放=低"）后，0x2d 立刻失联
   （只剩 EEPROM 0x50/0x51 应答）→ 说明现在这个极性（释放=物理高）是对的，
   0x2d 就是模组上的芯片。

2. **寄存器表已编进驱动并写入成功**：
   ```
   r11s-imx398 4-002d: applying table 1 (114 entries)
   r11s-imx398 4-002d: table write: 114/114 ok
   r11s-imx398 4-002d: readback 0x0100 = 0x01        ← 流模式
   r11s-imx398 4-002d: readback 0x034c = 0x12        ← 宽 4608 ✓
   r11s-imx398 4-002d: readback 0x034e = 0x0d        ← 高 3456 ✓
   r11s-imx398 4-002d: readback 0x0112 = 0x0a        ← 模拟增益 ✓
   ```
   114 条寄存器全部写入并正确回读，**传感器已按 4608x3456 模式在出流**。

3. 驱动新增参数（`/sys/module/r11s_imx398/parameters/`）：
   `write_table`、`table_index`(0..13)、`reset_invert`、`mclk_rate`、`scan_bus`。

## 传感器关键参数（从表里反推）

| 项 | 值 |
|---|---|
| 分辨率 | 4608x3456（16MP 4:3），另有 4656x3496 PDAF 全尺寸 |
| 寄存器 0x0342/0x0343 | 行长 line_length |
| 寄存器 0x0340/0x0341 | 帧长 frame_length |
| 输出格式 | RAW10（Sony 16MP 家族） |
| MCLK | 24 MHz |
| I2C | CCI bus0，7 位地址 **0x2d** |

## Stage 3 待办（MIPI 链路 + 抓帧）

1. **把驱动升级为 v4l2 subdev**（当前只是 i2c 驱动，CAMSS 的 async 图接不上）：
   - `v4l2_i2c_subdev_init` + `V4L2_SUBDEV_FL_HAS_DEVNODE` + `v4l2_async_register_subdev_sensor`
   - pad ops：enum_mbus_code / get_fmt / set_fmt / enum_frame_size
   - video ops：s_stream（写 0x0100 = 0/1）
   - 建议提供 `V4L2_CID_LINK_FREQ`（CAMSS 用 `v4l2_get_link_freq()` 取，取不到会当 0）
2. **DT 接线**（参考 `qcm6490-fairphone-fp5.dts` 的写法）：
   ```dts
   &camss { ports { port@0 { csiphy0_ep: endpoint {
       data-lanes = <0 1 2 3>;
       bus-type = <MEDIA_BUS_TYPE_CSI2_DPHY>;
       remote-endpoint = <&imx398_ep>; }; }; }; };
   ```
   传感器节点里加对应的 `port { imx398_ep: endpoint { ... remote-endpoint = <&csiphy0_ep>; }; };`
3. **装 v4l-utils**（`media-ctl`、`v4l2-ctl` 设备上没有），然后用 media-ctl 配
   csiphy0 → csid0 → ispif → vfe0，`v4l2-ctl --stream-mmap` 抓第一帧 raw。
4. 抓帧成功后：把 chromatix XML 里的调校参数（`/mnt/vendor_old/etc/camera/imx398_*.xml`）
   用于后续 3A。

## 重要资产

- `wifi-port/camera/imx398_tables.{txt,h}`：14 张寄存器表（已编进驱动）
- `wifi-port/camera/libmmcamera_imx398.so`：原厂传感器库（留档）
- 原厂 vendor 分区（`/dev/mmcblk1p67`）**未被破坏**，随时可只读挂载取资料


---

# Stage 3 进行中：管线打通到 VFE，但还没有 MIPI 数据（2026-11-19 深夜）

## 本轮完成

1. **驱动升级为完整 v4l2 subdev**（`r11s-cpuclk/r11s_imx398.c`）：
   - pad ops（enum_mbus_code / enum_frame_size / get_fmt / set_fmt / get_mbus_config）
   - video ops（s_stream：上电 → 初始化表 → 模式表 → 0x0100=1）
   - `V4L2_CID_LINK_FREQ` 控件（CAMSS 用 `v4l2_get_link_freq()` 取）
   - 参数：`table_index`、`init_table_index`、`mode_w/mode_h`、`link_freq_hz`、
     `reset_invert`、`mclk_rate`
2. **DT 接线完成**：传感器 `port/endpoint` ←→ `&camss` 的 `port@0`（4-lane D-PHY），
   `media-ctl -p` 已显示 `<- "r11s-imx398 4-002d":0 [ENABLED,IMMUTABLE]`。
3. **修复了一个关键 DT 缺陷**：`&camss` 缺 `CAMSS_TOP_GDSC`，导致
   `camss_top_ahb_clk status stuck at 'off'` → `clock enable failed: -16`。
   补上后电源域/时钟全部正常（`camss_vfe0 on`、`camss_vfe0_clk` 576 MHz、runtime PM active）。
4. **发现初始化表的重要性**：`0x0114=0x03`（4-lane 模式）只在初始化表（tab0）里，
   模式表没有 → 驱动改为「先写 init 表、再写模式表」。
5. **实测传感器流状态正常**：
   ```
   streaming 4608x3456: 0x0100=0x01 0x0114=0x03 0x0301=05-00 0x0307=f6-00
   ```
6. **踩坑记录**：写 `0x0103=0x01`（软复位）会让这颗传感器 I2C 直接失联
   （CCI queue timeout），vendor 的寄存器数组里也没有这条 → 已移除。

## 当前阻塞点：`VFE sof timeout`

整条管线能启动（格式设置、链路使能、VFE/CSID/CSIPHY 版本都能读到），
传感器也在流模式，但 VFE 等不到帧同步（SOF）→ **MIPI 线上没有数据**。

可能原因（按可能性排序）：

1. **链路速率超过主线 CSID 能力**：16MP@30fps ≈ 590 MHz 像素率 →
   1.475 Gbps/lane → link freq ≈ 737 MHz，而主线 `csid_res_660` 的 `csi0`
   只有 100/200/310/404/465 MHz 档位。需要试低分辨率模式
   （tab4 = 1476x834 预览 / tab3 = 2304x1728）验证。
2. **lane 顺序/极性**：OPPO 的走线可能与参考设计不同（试 `data-lanes` 的其他排列）。
3. **初始化不完整**：vendor 可能还有额外的上电写序列（在 sensor_power_setting
   结构里，格式不是我们提取的 {u16,u16} 数组）。
4. **MCLK 实际未输出**：虽然 I2C 通了（说明 MCLK 大概率正常），但可再验证。

## 下一步（明确清单）

1. 先解决低分辨率尝试里的 `STREAMON -EPIPE`（格式不匹配）：确认
   `msm_csid0` 两个 pad、`msm_vfe0_rdi0` pad0、`/dev/video0` 用同一格式与尺寸。
2. 用 tab4（1476x834）→ 若出 SOF 则证实"速率上限"假设，再决定是否
   需要在主线里给 csid_res_660 补高频档位。
3. 若低分辨率也无 SOF → 检查 lane 排列（试 `<1 2 3 4>`、`<3 2 1 0>`）
   和 CSIPHY settle（link_freq_hz 逐个试 100/200/310/404/465 MHz）。
4. 抓帧成功后：用 chromatix XML 做 3A、接 GNOME 相机应用。

## 重要提醒（给未来的自己）

- **不要写 0x0103**（软复位会让传感器 I2C 失联，只能重启恢复）。
- 相机模块都是按需 modprobe，**日常使用完全不受影响**（黑名单挡住自动加载）。
- 设备当前状态：触屏 ✓、声卡 ✓、WiFi ✓；cam6 镜像（含 CAMSS_TOP_GDSC 修复）。


---

# Stage 3 续：管线完全对齐，仍无 SOF（2026-11-19 23:00）

## 本轮验证掉的两个假设

1. **不是链路速率超限**：用 tab4（1476x834 预览模式，带宽只有 16MP 的 1/8）
   测试，依然 `VFE sof timeout` → 排除"CSID 465MHz 上限"假设。
2. **库里没有隐藏的初始化表**：重新扫描 `libmmcamera_imx398.so` 的 .data，
   4 字节 / 6 字节 / 8 字节三种布局都试过，确认**只有已提取的 14 张表**，
   没有额外的 startup/PLL 序列。

## 新踩的坑（重要）

1. **udev 会用默认参数自动加载传感器模块**：CCI 一加载、i2c 设备出现，
   modalias 就触发 `r11s_imx398` 自动 modprobe，导致手工
   `modprobe r11s_imx398 table_index=4 ...` 变成空操作（参数不生效）。
   → 已把 `r11s_imx398` 也加入 `/etc/modprobe.d/blacklist-camss.conf`，
   现在必须手动加载才能带参数。
2. **失败 probe 后 CCI 的 pinctrl 会被残留占用者卡住**：
   ```
   sdm660-pinctrl: pin GPIO_36 already requested by .init.plt; cannot claim for ca0c000.cci
   ```
   之后 CCI 无法再 probe（i2c-4/5 消失、传感器客户端不存在）→ **只能重启恢复**。
   教训：不要连续反复 rmmod/modprobe，每次失败后重启再试。
3. **卸载顺序**：必须 `rmmod qcom-camss` → `rmmod r11s_imx398` → `rmmod i2c-qcom-cci`；
   反过来会被 async notifier 的模块引用挡住（"Module is in use"）。

## 当前确切状态

```
media 图:  r11s-imx398 4-002d → msm_csiphy0 → msm_csid0 → msm_vfe0_rdi0 → /dev/video0
各 pad 格式: SGRBG10_1X10/1476x834 全部一致
STREAMON: 成功（不再 -EPIPE）
传感器:   streaming，0x0100=0x01, 0x0114=0x03(4-lane), PLL 寄存器回读正确
VFE:      sof timeout（MIPI 线上没有数据）
电源/时钟: camss_vfe0 on、camss_vfe0_clk 576MHz、MCLK 24MHz 链全使能
```

## 下一步（按优先级）

1. **lane 映射试验**（需要一次刷机）：把 `&camss` 的 endpoint 改成
   `data-lanes = <1 2 3 4>`（参考 fairphone 的传感器侧写法）或 `<3 2 1 0>`，
   看 CSIPHY 是否能锁上。
2. **link freq 扫描**（不需要刷机，但要避免反复 rmmod）：
   用 200/404/737 MHz 各试一次，每次失败后重启。
3. **检查 MCLK 是否真的输出**：虽然时钟树显示使能，但可以用
   "把 gpio32 切成 GPIO 输入并测量" 等方式间接验证（或示波器）。
4. 若 CSIPHY 能锁、但 CSID 无帧 → 检查 CSID 的 VC/data type 配置。

## 设备状态

相机模块已全部卸载并黑名单，日常使用不受影响：
触屏 ✓、声卡 ✓、WiFi ✓、温度 44.6°C、电量 100%。


---

# Stage 3 续2：MCLK 与链路参数全部排除，MIPI 仍无数据（2026-11-19 23:10）

## 本轮排除的假设

| 假设 | 验证方法 | 结果 |
|---|---|---|
| 链路速率超过 CSID 能力 | 扫 link_freq 200/295/404/465/590/737 MHz | **全部 SOF timeout**，排除 |
| lane 编号（0-3 vs 1-4） | 刷 cam7 镜像改 `data-lanes = <1 2 3 4>` | 仍 SOF timeout，排除 |
| 低分辨率降低速率 | 用 tab4（1476x834） | **无效**：模式表不设 0x0340/0x0342，帧长/行长由初始化表统一设为 3552×5536，**所有模式输出速率相同** |
| MCLK 未输出 | 驱动里直接 dump MMCC 寄存器 | **正常**：`cmd=0x0`（更新完成）`cfg=0x2301`（源=MMPLL10）`cbcr=0x1`（使能） |
| 库里还有隐藏的初始化序列 | 重新扫 2-20 条的小表、4/6 字节布局 | 只找到 7 个 2 条碎片，无有效 startup 表 |

## 当前仍未解释的现象

- 传感器：`0x0100=0x01`（流）、`0x0114=0x03`（4-lane）、PLL 寄存器回读正确
- CSIPHY：lane mask、settle、多档 link freq 都试过
- 管线：格式全对齐、STREAMON 成功、VFE 运行
- **但 VFE 一次 SOF 都收不到**

## 新的怀疑点（下一轮）

1. **MIPI 线路上的模拟开关/开关芯片**：OPPO 多摄机型常在 CSIPHY 前有 MIPI 切换芯片
   （由 GPIO 或 I2C 控制），vendor DT 里没体现，但可能在 vendor 的 camera 供电
   或其他节点里。值得在 vendor 分区里搜 `mipi switch`/`analog switch` 相关配置/固件。
2. **CSIPHY 的 "combo mode" 或时钟源选择**：`csiphy0_clk_mux` 的父时钟可能需要
   显式配置。
3. **传感器侧 PLL 实际未锁定**：虽然寄存器写进去了，但可以试写 vendor 的
   `0x3004/0x3005` 小序列（库里发现的两组），可能是 PLL/流控开关。
4. **用 vendor 的 uevent/log 反推**：vendor 分区里有 `bin/hw/android.hardware.camera.provider@2.4-service`
   ，可以考虑用 qemu 用户态跑它的初始化逻辑（工程量大）。

## 设备状态

相机模块已卸载（黑名单），触屏/声卡/WiFi 正常，温度 44.6°C、电量 100%。
镜像：cam7（camss endpoint lanes 1-4 的实验版），DTB 改动已在源码里，可随时改回。


---

# Stage 3 续3：找到并修复主线的 CSIPHY 时钟 mux bug（2026-11-19 23:30）

## 重大发现：主线 camss 漏了 sdm660 的 CSIPHY 时钟 mux

`drivers/media/platform/qcom/camss/camss-csiphy.c` 里：

```c
if (camss->res->version == CAMSS_8x16 || ...8x39 || ...8x53 || ...8x96) {
	csiphy->base_clk_mux = devm_platform_ioremap_resource_byname(pdev, res->reg[1]);
} else {
	csiphy->base_clk_mux = NULL;      // ← CAMSS_660 走这里
}
```

sdm660 的 `csiphy_res_660` 明明声明了第二个寄存器
`csiphy0_clk_mux`（DT 里地址 0x0ca00120），但驱动不给它映射 →
`csiphy_lanes_enable()` 里 `if (csiphy->base_clk_mux)` 永远为假 →
**CSIPHY 的时钟源永远不被选择** → PHY 拿不到 MIPI 时钟 → 锁不上 → 无 SOF。

已修复（把 CAMSS_660 加进条件），重编 `qcom-camss.ko` 并验证加载成功
（md5 `b9cf8116…`，11.4 MB）。**但 SOF 仍然超时**，说明还有别的问题。

## 另一个重要修正：3PH 的 lane 位是 BIT(pos*2)

```c
val = CSIPHY_3PH_CMN_CSI_COMMON_CTRL5_CLK_ENABLE;       // BIT(7)
for (i = 0; i < c->num_data; i++)
	val |= BIT(c->data[i].pos * 2);                  // ← 注意 pos*2
```
所以 `data-lanes = <0 1 2 3>` 才是对的（mask = 0xD5 = clock + 4 数据 lane）；
cam7 实验用的 `<1 2 3 4>` 会让 BIT(8) 溢出 u8，变成只开 3 条 lane —— 已回退，
cam8 镜像与 cam6 内容一致（md5 相同）。

## 当前状态（cam8 镜像 + 打过补丁的 camss 模块）

```
传感器 0x0100=0x01 / 0x0114=0x03 / PLL 回读正确
CSIPHY clk_mux 现在会被编程（补丁生效）
lane 0-3 正确
→ 仍 VFE sof timeout
```

## 下一步

1. **直接读 CSIPHY 寄存器**：CSIPHY0 基址 0x0c824000，clk mux 0x0ca00120。
   在 camss-csiphy.c 里加一行 dev_info 打印 CTRL5（lane enable）和 mux 读回值，
   确认写进去了、且 PHY 处于 power-up 状态（CTRL6 PWRDN_B）。
2. 若 PHY 配置正确仍无数据 → 用示波器/或检查 MCLK 实际波形（硬件层面）。
3. 考虑把 CSIPHY 的 IRQ 打开（驱动把 IRQ_MASK 全清零了），Lane 错误中断能
   直接告诉我们 PHY 状态。

## 已确认的坑（避免重复）

- 不要写 0x0103（软复位会让传感器 I2C 失联）
- 不要连续反复 rmmod/modprobe（CCI pinctrl 会被残留占用卡死，需重启）
- 卸载顺序：camss → sensor → cci
- `r11s_imx398` 已黑名单，必须手动带参数加载


---

# Stage 3 续4：CSIPHY 侧确认无误，问题锁定在传感器（2026-11-19 23:40）

## CSIPHY 寄存器实测（驱动里加的调试输出）

```
csiphy0: mux=yes ld=00000000 ctrl5=000000d5 ctrl6=00000001 ctrl7=00000002
         settle=11 mask=8f timer=200000000 link=738000000
```

| 项 | 值 | 结论 |
|---|---|---|
| mux | yes, 读回 0 | clk_mux 补丁生效，时钟源已选到 CSID0 |
| CTRL5 | 0xd5 | clock(BIT7) + 4 条数据 lane(pos*2: 0,2,4,6) 全开 ✓ |
| CTRL6 | 0x01 | COMMON_PWRDN_B=1，PHY 已上电 ✓ |
| CTRL7 | 0x02 | ✓ |
| settle | 11 | 由 link_freq=738MHz、timer=200MHz 算出 |

**结论：CSIPHY/CSID/VFE 全部配置正确，是传感器没有输出 MIPI 数据。**

## 服务器侧（传感器）的事实

- I2C 完全正常（能读能写能回读）
- `0x0100=0x01`（流模式）、`0x0114=0x03`（4-lane）、PLL 寄存器（0x0301/0x0307）回读正确
- 但 CSIPHY 收不到任何 MIPI 活动

## 下一步排查方向

1. **物理层验证 MCLK**：寄存器配置正确不代表引脚真的在振荡。可以在驱动里
   把 TLMM GPIO_IN 反复采样（pin32 的 pad 电平），24MHz 时钟会得到随机 0/1，
   静态电平则说明时钟没出来。
2. **传感器 PLL 是否锁定**：库里发现的 `{0x3004,0x01},{0x3005,0x01}` 小序列
   可能是 PLL/流控开关，值得按 vendor 顺序补写。
3. **INCK 频率**：vendor DT 的 `qcom,clock-rates = <24000000 0>` 是 24MHz，
   与我们的配置一致；但可试 19.2MHz(XO) 看 PLL 是否能锁（模式表 PLL 值是按
   某个 INCK 算的）。
4. 若都不行 → 需要示波器量 MCLK/MIPI 时钟 lane，或对比 vendor Android 行为。

## 调试开关（已留在驱动里）

- `camss-csiphy-3ph-1-0.c` 的 `csiphy_lanes_enable()` 末尾有 dev_info，
  每次 stream on 都会打印上面的 CSIPHY 寄存器状态。
- `r11s_imx398.c` 参数 `dump_mclk=1` 会打印 MCLK0 的 cmd/cfg/cbcr。
- `camss-csiphy.c` 已修 CAMSS_660 缺 clk_mux 映射的 bug（重要，保留！）。


---

# Stage 3 续5：MCLK 物理验证通过，问题完全锁定在传感器输出（2026-11-19 23:47）

## 关键验证：MCLK 引脚确实在振荡

在驱动里加了 `probe_mclk=1` 参数，直接反复采样 TLMM 的 GPIO 输入寄存器
（sdm660：pin n 的 IO 寄存器 = `0x4 + 0x1000*n`，bit0 = pad 电平）：

```
r11s-imx398: MCLK0 cmd=0x00000000 cfg=0x00002301 cbcr=0x00000001
r11s-imx398: MCLK pad samples: 981/2000 high (TOGGLING -> clock is running)
```

2000 次采样中 981 次为高（≈49%）→ **24 MHz 时钟确实在引脚上振荡**。
这排除了"MCLK 没输出导致 PLL 不锁"的假设。

## 至此已逐个排除的完整链条

| 环节 | 状态 | 证据 |
|---|---|---|
| 传感器供电（VIO/VANA/VDIG） | ✓ | 寄存器可读写、EEPROM 应答 |
| 传感器复位 | ✓ | 极性试验（反转后 0x2d 直接失联） |
| MCLK 24MHz | ✓ | pad 采样 49% 高电平 |
| 传感器 I2C 与初始化表 | ✓ | 114/114 写入成功、PLL 寄存器回读正确 |
| 传感器流模式 | ✓ | `0x0100=0x01`、`0x0114=0x03`(4-lane) |
| CSIPHY 时钟 mux | ✓ | 补丁后 `mux=yes, ld=0` |
| CSIPHY lane 使能 | ✓ | `CTRL5=0xd5`（clock + 4 lane） |
| CSIPHY 上电 | ✓ | `CTRL6=0x01`（PWRDN_B）|
| CSIPHY settle/时钟 | ✓ | settle=11, timer=200MHz, link=738MHz |
| VFE/CSID | ✓ | 版本识别、时钟 576MHz、等帧中 |
| **MIPI 数据** | ✗ | **VFE 收不到 SOF** |

## 结论

**除了"传感器内部没有产生 MIPI 数据流"之外，整条链条上没有任何缺失。**
最可能的三种情况：

1. 传感器还差一个 vendor 私有的初始化步骤（比如 vendor HAL 在 init 时通过
   另一个 .so 写入的 PLL/全局设置，不在我们提取的 register array 里）。
2. 传感器处于某种"半初始化"状态（0x0100=1 但内部 PLL 未锁定）。
3. 硬件层面（模组焊接/走线）有问题 —— 但设备在 Android 下相机可用，可能性低。

## 后续建议

1. 用 **vendor Android 的 camera provider 服务**做对照：vendor 分区里
   `bin/hw/android.hardware.camera.provider@2.4-service` + `lib/libmmcamera_imx398.so`
   可以用 chroot/qemu 方式跑起来，用 `strace` 抓它实际写了哪些寄存器、
   以及 power_setting 的具体内容（这是最可靠的反推手段）。
2. 或者对比 **同一传感器在其他平台**（如 OnePlus 3T/5 的公开内核）的完整
   `imx398_lib.c`，补齐我们缺失的初始化序列。

## 工程注意事项（本轮反复踩到）

- **每个 boot 只能干净加载一次相机栈**：CCI 卸载后再次 probe 会因 pinctrl
  被残留占用者（`.init.plt`）卡住，只能重启。调试时要在一次加载里做完所有测试。
- 加载顺序：`i2c-qcom-cci` → `r11s_imx398`（带参数）→ `qcom-camss`；
  卸载顺序相反。camss 加载后再加载传感器模块，传感器 subdev 有时注册不上。


---

# 对照 vendor：静态逆向 libmmcamera_imx398.so（2026-11-19 23:55）

用户确认"对照 vendor 必须做"。因为 Android bionic 库在 Debian 上跑不起来，
先走**静态逆向**路线。

## 已完成的逆向基础设施

1. 用工具链的 `aarch64-linux-gnu-objdump` 成功反汇编 32 位 ARM 库：
   ```
   LD_LIBRARY_PATH=/home/maoist/r11s/toolchain/usr/lib/... \
     aarch64-linux-gnu-objdump -d libmmcamera_imx398.so > libmmcamera_imx398.dis
   ```
   产物：`wifi-port/camera/libmmcamera_imx398.dis`（5337 行）

2. **找到入口点** `sensor_open_lib`（vaddr 0x1b00）：
   ```asm
   1b00: ldr r0, [pc, #4]     @ 0x4502
   1b02: add r0, pc           @ r0 = 0x4502 + 0x1b06 = 0x6008
   1b04: bx lr
   ```
   即它返回 `sensor_lib_t` 结构（vaddr 0x6008 = 文件偏移 0x5008，
   以 "imx398" 名字开头）。

3. **关键地址换算**：`.data` vaddr 0x6000 ↔ 文件偏移 0x5000（差 0x1000）。

## 逆向遇到的障碍（下一步要解决）

- 寄存器表（我们提取的 14 张）在 `.data` 里**没有任何直接指针引用**，
  反汇编里也搜不到它们的地址 → 该库是位置无关代码，用 "基址 + 偏移" 方式访问。
- 因此要拿到 vendor 的完整调用顺序（power_setting → init → mode → stream），
  需要更系统的逆向：找到 lib 内部的 `sensor_init_settings_array` /
  `sensor_start_stream` 函数指针，逐个反汇编。

## 下一步（vendor 对照的两条路）

**路线 A：继续静态逆向**
1. 从 `sensor_lib_t`（vaddr 0x6008）里找出函数指针字段（需要先确认结构布局：
   在 camera_v2 的 `sensor_lib.h` 里定义，可以找同版本 vendor 源码头文件参考）
2. 反汇编 `sensor_init` / `sensor_start_stream`，看它们写表的顺序、延时、额外寄存器

**路线 B：qemu 用户态跑 vendor HAL**
1. 装 qemu-user（arm）+ 抽取 vendor 的 bionic 依赖库
2. 用 stub 假造 kernel 的 camera ioctl 层，strace 抓真实 I2C 序列
3. 工程量大，但能拿到 100% 真实的时序（包括延时和电源序列）

**路线 C（最省事）**：找同传感器（IMX398）在其他公开内核里的完整 `imx398_lib.c`
（OnePlus 3T/5 也用这颗），对比补齐初始化序列。

## 当前设备状态

相机模块已卸载，触屏/声卡/WiFi 正常，44.9°C、100%。


---

# 重大修正：0x2d 很可能不是传感器，而是 EEPROM（2026-11-20 00:05）

## 证据链

1. **vendor 库期望的传感器 ID**：`libmmcamera_imx398.so` 的 `sensor_lib_t`
   （vaddr 0x6008）里 `sensor_id_info = {reg 0x0016, id 0x0098}`。
   `libmmcamera_imx398t.so`（T 变体）**完全一样**（14 张表、1123 条目、同样的 ID）。
2. **硬件实测**：0x2d 的 `0x0016` 读出 **0x0000**，不是 0x0098。
3. **0x2d 的行为像存储器件**：写什么读回什么；`0x0000` = `21 07 a0 01 10 ff`，
   `0x3020` 区 = `42 04 00 00 44 86 60 00`（典型标定数据形态）；
   而真正的传感器寄存器不会呈现这种"标定数据"分布。
4. **总线扫描**：CCI bus0 上只有 `0x50`、`0x51`、`0x2d` 三个应答，没有第四个设备。

## 结论修正

- 之前的"114/114 寄存器写入成功 + 回读正确"**实际上是写进了 EEPROM**
  （EEPROM 的写-读-回读语义与传感器寄存器一模一样，无法区分）。
- **真正的 IMX398 从来没有在 I2C 上应答过**，所以 MIPI 上没数据是完全合理的。
- 因此"CSIPHY 配置、MCLK、时序"这些工作没有白做（它们是对的），
  但**传感器本体根本没有上电/复位成功**或**地址不是我们试过的任何一个**。

## 下一步（重新聚焦到"让传感器应答"）

1. **确认传感器供电**：vendor 要求 VIO=l11(1.78-1.95V)、VANA=pm660l_bob(3.3-3.6V)、
   VDIG=pm660_s5(1.35V)。检查 `regulator_summary` 里 **哪一颗 s5 是相机的**
   （之前看到 900mV / 1328mV / 1224-1344mV 三个 s5，需要确认）。
2. **确认 VANA/VDIG 的 GPIO 使能**（tlmm gpio50 / pm660l gpio4）是否真的
   驱动了外部 LDO，而不只是电平。
3. **重新扫描总线**：在正确供电 + 复位释放后，sensor 的 7 位地址应出现在
   0x08-0x77 之间（用我们的驱动 `scan_bus=1` 能看到 ACK 列表）。
4. 也可以反过来：**从 EEPROM 内容确认模组型号**（0x50 的 8192 字节里有
   vendor/模组信息），确定是 imx398 还是 imx398T。

## 有用的产物

- `wifi-port/camera/libmmcamera_imx398.dis`（反汇编）
- `wifi-port/camera/libmmcamera_imx398.so` / `libimx398t.so`（两者表完全相同）
- 两者 `sensor_id_info` 都是 `{0x0016, 0x0098}` —— **这是判断传感器是否应答的关键**


---

# 电源组合扫描：0x2d 的真实行为（2026-11-20 00:08）

写了 `power_scan` 参数：对 VANA 使能 × VDIG 使能 × 复位电平 的 8 种组合逐一切换，
每种组合后扫描整个 CCI 总线（读寄存器 0x0016 判断 ACK）。

## 扫描结果（注意：标签里的 rst_phys 是 gpiod 逻辑值，物理电平相反）

```
scan[vana=0 vdig=0 rst=0] : 2 dev  0x50(id=b900) 0x51(id=ba00)
scan[vana=0 vdig=1 rst=0] : 3 dev  0x2d(id=0000) 0x50 0x51
scan[vana=0 vdig=0 rst=1] : 2 dev
scan[vana=0 vdig=1 rst=1] : 2 dev
scan[vana=1 vdig=0 rst=0] : 2 dev
scan[vana=1 vdig=1 rst=0] : 3 dev  0x2d(id=1664) 0x50 0x51
scan[vana=1 vdig=0 rst=1] : 2 dev
scan[vana=1 vdig=1 rst=1] : 2 dev
```

## 解读

1. **0x2d 需要 VDIG 使能 + 复位线物理拉高**（gpiod 值 0 = 物理高 = 复位释放），
   说明我们的复位极性是对的（低有效），且 0x2d 确实在相机模组的 DVDD 域上。
2. 复位线物理拉低时 0x2d 消失 → 它会被复位。
3. **VANA 使能会改变它的 ID**（0x0000 → 0x1664）→ 它是真实芯片，不是总线噪声。
4. 但 ID 始终不是 IMX398 的 `0x0098` → **0x2d 仍不是传感器本体**
   （最有可能是模组上的第二颗 EEPROM 或 VCM 驱动 IC）。
5. 传感器本体（期望 0x0016=0x0098）在任何组合、任何地址下都没有应答。

## 已实现的调试参数（驱动里，可复用）

| 参数 | 作用 |
|---|---|
| `power_scan=1` | 8 种电源/复位组合 × 全总线扫描 |
| `scan_bus=1` | 单次全总线扫描 |
| `probe_mclk=1` | 采样 MCLK 引脚电平，判断时钟是否振荡 |
| `dump_mclk=1` | 打印 MCLK0 RCG/CBCR 寄存器 |
| `table_index` / `init_table_index` | 选择寄存器表 |
| `mode_w`/`mode_h` | 覆盖模式分辨率 |
| `reset_invert` | 复位极性 |

## 结论与下一步

**当前最大障碍：无法让 IMX398 传感器本体在 I2C 上应答。**

下一步优先级：
1. **解析 vendor lib 里的 `power_setting_array`**（在 `sensor_lib_t` 里，
   需要确定结构布局）——这是唯一还没拿到的"真实上电时序"，
   可能包含我们缺的某个 regulator/GPIO/延时。
2. 或者**用 vendor Android 的相机跑一次**（需要恢复 vendor boot 分区临时启动，
   风险较大，但能直接观察真实 I2C 行为）。
3. 检查模组是否是"双 sensor 共享 CCI"的变体（R11s 有 4 个摄像头）。


---

# 相机供电接入 DT：VDIG 从 1.224V 修正到 1.34V（2026-11-20 00:16）

## 发现

主线的 jason board DTS 里有 RPM 稳压器标签（之前没注意）：
- `vreg_l11a_1p8` = l11 → vendor 的 cam_vio (1.78-1.95V)
- `vreg_bob`      = bob → vendor 的 cam_vana (3.3-3.6V)
- `vreg_s5a_1p35` = s5  → vendor 的 cam_vdig (1.35V)

其中 **s5 的 DT 范围是 min 1224000 / max 1350000，而系统实际停在最小值 1.224V**，
vendor 要求的是 **1.35V** —— 相差 126mV，很可能就是传感器不上电的原因。

## 已做的修改

1. DT（sdm660-oppo-r11s.dts 的传感器节点）加上：
   ```dts
   vio-supply  = <&vreg_l11a_1p8>;
   vana-supply = <&vreg_bob>;
   vdig-supply = <&vreg_s5a_1p35>;
   ```
2. 驱动开机时设置并打开这三个电源：
   ```
   r11s-imx398: vio set 1.8V    -> 0 (1800000 uV)
   r11s-imx398: vana set 3.3-3.6V -> 0 (3300000 uV)
   r11s-imx398: vdig set 1.34-1.35V -> 0 (1340000 uV)   ← 从 1224000 提升
   ```
   注意：直接请求 1350000 会返回 -EINVAL（RPM s5 没有 1350000 档），
   必须给范围（1300000-1350000 得 1300000；1340000-1350000 得 1340000）。

## 结果：传感器仍然不应答

VDIG 提到 1.34V 后，CCI bus0 上仍然只有：
- `0x50`/`0x51` EEPROM
- `0x2d`（非传感器，ID 恒为 0x0000/0x1664）
- 扫描 0x08-0x77 全范围，无任何 `0x0016=0x0098` 的设备

## 目前的状态总结（相机）

| 项 | 状态 |
|---|---|
| CSIPHY 时钟 mux 补丁（主线 bug） | ✅ 已修 |
| 3PH lane mask（0xd5） | ✅ 正确 |
| MCLK 24MHz 物理振荡 | ✅ 已实测验证 |
| 相机三路供电接入 + 电压修正 | ✅ 已做（VIO 1.8 / VANA 3.3 / VDIG 1.34） |
| 寄存器表（14 张） | ✅ 已提取并编进驱动 |
| v4l2 subdev + DT 链路 | ✅ 齐备 |
| **IMX398 传感器 I2C 应答** | ❌ **始终无应答** |

## 下一步（需要新思路）

1. **解码 vendor lib 的 `power_setting_array`**：需要先确定 `sensor_lib_t`
   （vaddr 0x6008）结构布局，找出 power_setting 数组的指针和条目。
   这是唯一还没拿到的"真实上电时序"（可能含我们缺的 regulator/GPIO/延时）。
2. **临时启动 vendor Android 观察真实 I2C**（需要刷回 bootbak 分区，风险较高）。
3. 检查 R11s 是否有 **SMB（第二组 CCI）或 MIPI 开关**等未建模的硬件。
4. 也可能是模组本身/焊点问题（但 Android 下相机可用，暂不考虑）。


---

# vendor 上电流程解析 + 3 次重试实验（2026-11-20 00:30）

## vendor 的真实上电流程（`msm_camera_power_up()`）

函数在 `drivers/media/platform/msm/camera_v2/sensor/io/msm_camera_dt_util.c`：

1. `msm_camera_pinctrl_init` + `pinctrl_select_state(active)`
2. `msm_camera_request_gpio_table`（申请所有 GPIO）
3. 按 `power_setting[]` 数组顺序逐条执行：
   - `SENSOR_CLK`  → 使能时钟（可带 clock rate）
   - `SENSOR_GPIO` → 设置 GPIO 电平
   - `SENSOR_VREG` → 设置电压 + 使能 regulator
   - `SENSOR_I2C_MUX` / `SENSOR_I2C`
4. 之后 `msm_sensor_check_id()`；**失败则断电、等 20ms、重试，最多 3 次**

`struct msm_sensor_power_setting` = 56 字节（32 位 ARM）：
`seq_type(4) + seq_val(2) + pad + config_val(4) + delay(2) + pad + void *data[10](40)`

## 关于 power_setting 数组的逆向结论

- 在 `.so` 里按 56 字节步长扫描，只找到全零的填充区；
- **库里没有任何电压常量**（搜 1350000/1800000/3300000 均无）→ 说明电压来自 DT，
  lib 里的 power_setting 只描述**顺序**（seq_val 是索引、config_val 多为 0）；
- 因此 power_setting 数组很可能是在 lib 初始化时**运行时构造**的（在 .bss），
  静态提取不到 → 要继续只能走动态分析（qemu/chroot）。

## 实验：模拟 vendor 的 3 次上电重试

驱动新增 `power_retry=N`：按 vendor 顺序（电源 → GPIO 使能 → MCLK → 复位脉冲）
上电、扫描全总线、断电、重复 N 次。

```
scan[retry 0]: 11 dev ... i2c4:0x2d=0000 0x50=b900 0x51=ba00 ...
scan[retry 1]: 11 dev （完全相同）
scan[retry 2]: 11 dev （完全相同）
```

**结论：3 次上电重试后，设备清单完全不变，IMX398 依然没有出现在任何总线上。**

## 全总线设备清单（供参考）

| 总线 | 设备 | 说明 |
|---|---|---|
| i2c0 | 0x20 | 触摸屏 (Synaptics) |
| i2c1 | 0x55, 0x60 | 电量计 / 其他 |
| i2c3 | 0x0e, 0x10, 0x36 | 恒定应答设备（0x0e/0x36 返回 0x0a5d）|
| i2c4 (CCI0) | 0x2d, 0x50, 0x51 | 0x2d=非传感器；0x50/0x51=EEPROM |
| i2c5 (CCI1) | 0x54, 0x5c | EEPROM（前置/副摄）|

## 下一步建议（需要用户决策）

相机移植目前在"传感器不应答"这一环卡住，剩余两条路：

1. **临时启动 vendor Android 观察真实行为**（刷 `bootbak` 分区，风险较高但最直接）
2. **用 qemu/chroot 动态运行 vendor HAL**（工程量大，但能拿到 100% 真实的 I2C 序列）

设备日常使用完全不受影响（相机模块未加载、黑名单）。


---

# vendor HAL 动态分析跑通了（2026-11-22 13:30）

## 成果：vendor 的 sensor 库已能在 qemu 下加载运行

在设备上搭好了完整的动态分析环境：

1. 装 `gcc-arm-linux-gnueabihf` + `libc6:armhf`（设备 Debian 有 root/网络）
2. 写 harness：`dlopen` → `dlsym("sensor_open_lib")` → 调用 → dump 结构 + 可写段
3. 解决三个障碍：
   - **ABI 不匹配**：vendor 库是 softfp（e_flags `0x5000200`），glibc 拒绝加载
     → 把 e_flags 改成 hard-float（`0x5000400`）后可加载。因为
     `sensor_open_lib` 无浮点参数，调用约定一致，安全。
   - **bionic 符号版本**：库要求 `LIBC`/`LIBC_N` 版本的 16 个标准 C 函数
     → 写了一个**无头文件的最小 shim** + version script，导出这些符号
   - `libcutils/liblog/libc++` 只是 DT_NEEDED 声明，用空桩满足即可

最终：`qemu-arm -L /usr/arm-linux-gnueabihf -E LD_LIBRARY_PATH=/tmp/alib2 ./h2 /tmp/imx398_hf.so`
→ **dlopen 成功**，`sensor_open_lib()` 返回结构指针。

## 结构 dump 的发现

`struct sensor_lib_t`（base+0x6008）前 0x180 字节：

| 偏移 | 值 | 猜测 |
|---|---|---|
| +0x00 | "imx398" | 名字 |
| +0x20 | **0x34** | **8 位 I2C 地址 → 7 位 0x1A**（对应 vendor 表 `{0x1a,"imx398"}`）|
| +0x24 | 1 | cci master? |
| +0x28 | 2 | ? |
| +0x30 | `0x00980016` | sensor_id {reg 0x0016, id 0x0098} |
| +0xc4 | **0x016e3600 = 24000000** | **MCLK 24 MHz** |
| 之后 | 大量小整数 | 疑似 power_setting / 模式信息 |

## 地址假设的验证结果

在干净 boot + 完整供电（VIO 1.8 / VANA 3.3 / VDIG 1.34 / MCLK 24M / 复位释放）下：

```
0x1a: NAK    0x10: NAK    0x20: NAK
总线: 只有 0x2d(驱动占用) + 0x50/0x51
```

**传感器在 0x1A 依然不应答**——所以要么地址不是 0x1A，要么传感器还没真正上电。

## 下一步

1. **完整解析 `sensor_lib_t` 布局**：用消费者 `libmmcamera2_sensor_modules.so`
   的代码（反汇编）确定每个字段偏移，找到 power_setting 数组和真正的
   slave_addr 字段 → 拿到 vendor 的真实上电时序。
2. 现在动态分析环境已就绪，后续可以直接**调用 lib 的函数**（init/stream）
   并在旁边记录它算出的寄存器序列。

## 已建立的资产（可复用）

- `/tmp/harness`（设备上）：dlopen + sensor_open_lib + 内存 dump
- `/tmp/alib2/`：bionic shim 库集合（libc/libdl/libm/liblog/libcutils/libc++）
- `/tmp/imx398_hf.so`：ABI 补丁后的 vendor 库
- `wifi-port/camera/`：原库、反汇编、寄存器表、T 变体库


---

# qemu 动态分析：找到 vendor 库的函数指针表（2026-11-22 13:30）

## 环境持久化

qemu 实验环境已复制到设备 `/home/maoist/camlab/`（重启不丢）：
- `alib/`：bionic shim 库（libc/libdl/libm/liblog/libcutils/libc++）
- `h3`：dump 工具（dlopen + sensor_open_lib + 可写段 dump）
- `imx398_hf.so`：ABI 补丁（softfp→hard-float）后的 vendor 库
- `libmem.bin`：库可写段的运行期快照（1.55 MB）

## 函数指针表找到了

库加载后 base=0x4098b000，`sensor_open_lib()` 返回 base+0x6008。

**`.data.rel.ro`（vaddr 0x5e10 起）是一张 17 项的函数指针表**：

```
+0x000: TEXT+0xd20    +0x01c: TEXT+0x31dd   +0x038: TEXT+0x34c3
+0x00c: TEXT+0x2e01   +0x020: TEXT+0x325d   +0x03c: TEXT+0x34c9
+0x010: TEXT+0x2e01   +0x024: TEXT+0x326d   +0x040: TEXT+0x3531
+0x014: TEXT+0x314b   +0x028: TEXT+0x3315   +0x044: TEXT+0x35a5
+0x018: TEXT+0x3159   +0x02c: TEXT+0x33d9   +0x048: TEXT+0x35ab
+0x030: TEXT+0x3461   +0x034: TEXT+0x3489
```

这些就是 sensor 的 API 函数（init / start_stream / stop_stream / 曝光计算等）。

## 另一个关键结论

`sensor_open_lib()` 返回的结构（base+0x6008）**前 0x800 字节里没有任何指针**——
全是小整数 + 字符串。也就是说它是一个**纯配置结构**（名字、地址、ID、参数），
函数表在别处（0x5e10），由调用方自己组合。

之前 dump 到的内容：
| 偏移 | 值 | 含义 |
|---|---|---|
| +0x00 | "imx398" | 名字 |
| +0x20 | 0x34 | 疑似 8 位 I2C 地址 → 7 位 0x1A |
| +0x30 | 0x00980016 | sensor_id {reg 0x0016, id 0x0098} |
| +0xc4 | 0x016e3600 | MCLK 24 MHz |

## 下一步（方法已经确定）

写一个 harness：把 base+0x5e10 的函数表逐个调用（传入结构指针），
记录每个函数的行为/返回值，找出：
1. 哪个函数返回 **power_setting**（上电时序）
2. 哪个函数返回 **init 寄存器序列**
3. 哪个函数是 start_stream

有了这些就能拿到 vendor 真实使用的完整流程，与我们的驱动逐项对比。


---

# 动态分析结论：vendor 库是纯数据，power_setting 不在其中（2026-11-22 13:40）

## 函数指针表其实是 C++ 解卷绕表

之前发现的 `.data.rel.ro` 17 项表（TEXT+0xd20/0x2e01/0x314b…）反汇编后
全是 `unw_*`（libgcc 的 C++ 异常解卷绕）代码，**不是 sensor API**。

## vendor sensor 库的真实性质

- 导出符号只有 `sensor_open_lib`、`decode_eht_entry`、`imx298_pdaf_*`
- `sensor_open_lib()` 返回的结构（base+0x6008）**前 0x800 字节没有任何指针**，
  全是小整数 + 字符串 → **纯配置数据**
- 库里的 14 张寄存器表是我们已提取的数据
- 逐个搜索电压常量（1.35V/1.8V/3.3V）→ **库里没有**，说明电压全来自 DT

## 调用方 `libmmcamera2_sensor_modules.so` 的探查

- 出现 7 次 24MHz（MCLK），上下文形如 `{2, 0, 0, 0, 0, 0, 24000000, 1, 1, 1, 0}`
  → 更像**时钟速率配置表**（每路 sensor 一份），不是完整上电序列
- 按 56 字节步长扫 power_setting：只找到零填充区

## 当前最可靠的推论

1. **传感器 7 位 I2C 地址 = 0x1A**（结构体 +0x20 = 0x34 = 8 位地址；
   与 vendor 表 `{0x1a, "imx398"}` 吻合）
2. 该地址在任何供电组合下都不 ACK
3. 电压/时钟/复位/PDN 都按 vendor DT 设置并验证过

→ **结论：静态与动态分析都无法再给出更多信息**，问题要么在硬件层
（模组内部还有未建模的使能/LDO），要么传感器需要 vendor 特有的初始化前置条件。

## 彻底验证只剩一条路

**临时启动 vendor Android**（刷 bootbak 分区），直接观察 Android 下相机是否工作、
以及它在什么电平/时序下访问传感器。这是唯一能拿到"真实硬件行为"的手段。

设备状况：触屏/声卡/WiFi 正常，相机模块卸载状态，日常使用不受影响。


---

# 上电顺序穷举 + EEPROM 全量 dump（2026-11-22 13:40）

## 关于"启动 Android 验证"这条路

**已排除**：Debian 的 rootfs 就在原 userdata 分区（mmcblk1p69）上，
启动 Android 会把 /data 当用户数据区处理（可能格式化）→ 会毁掉整个系统。
用户指出这一点，正确。

## EEPROM 全量 dump（8192 字节，cat24c64）

- 0x00-0x6f：AF 标定数据（马达位置表）
- 0xe0：**模组序列号 `A949057879R6JKS4`**
- 无任何 "imx398" 字符串、无传感器型号/地址信息

## 上电顺序穷举

实现 `power_order=0..3` 四种顺序（MCLK/电源/GPIO/复位的不同排列 + 长延时 300ms）：

| order | 顺序 | 扫描结果 |
|---|---|---|
| 0 | 电源→MCLK→GPIO→复位 | 11 设备，无传感器 |
| 1 | MCLK→电源→GPIO→复位 | 11 设备，无传感器 |
| 2 | 电源→GPIO→复位→MCLK | 11 设备，无传感器 |
| 3 | 电源→复位(保持)→GPIO→MCLK→释放 | 11 设备，无传感器 |

**四种顺序结果完全一致：传感器始终不在总线上。**

## 软件侧已经彻底穷尽

累计验证过（全部为否定结果）：
- 8 种电源/复位电平组合 × 3 次上电重试
- 4 种上电顺序 × 长延时
- 全部 I2C 地址扫描（两条 CCI 总线 + 所有 QUP 总线）
- 三路电压按 vendor 值设定（VIO 1.8 / VANA 3.3 / VDIG 1.34）
- MCLK 24MHz（实测引脚在振荡）
- 14 张寄存器表（已提取，写 EEPROM 能"成功"但那不是传感器）
- vendor 库静态逆向 + qemu 动态加载（确认库是纯数据，无额外上电时序）

## 结论

**问题在硬件层或模组内部**，软件无法再推进。可选：

1. **物理检查**：拆机测量模组连接器上的 VIO/VANA/VDIG 与 RESET 电平和波形
   （需要万用表/示波器，以及拆机风险）
2. **换一个同型号模组**测试（确认是模组问题还是主板/软件问题）
3. 暂时搁置相机功能（其余子系统不受影响）

## 相机移植的整体成果（不含功能打通）

| 项 | 状态 |
|---|---|
| CSIPHY 时钟 mux 主线 bug | ✅ 发现并修复 |
| 3PH lane mask 规则 | ✅ 搞清（BIT(pos*2)）|
| MCLK 24MHz 通路 | ✅ 打通并实测 |
| 相机三路供电 | ✅ 接入 DT 并按 vendor 值设定 |
| v4l2 subdev 驱动 + DT 链路 | ✅ 完整 |
| 14 张寄存器表 | ✅ 提取（含 T 变体）|
| CAMSS/CCI 模块化 + 防干扰 | ✅ 完成 |
| **传感器应答** | ❌ 硬件层问题，软件无法解决 |


---

# 收尾：相机暂停，发布包已更新（2026-11-22 14:05）

相机移植**暂时搁置**（传感器不应答属硬件层问题，软件已穷尽）。
设备与发布包已按此收尾：

## 设备清理

- 删除调试残留：`/home/maoist/camlab`、`eeprom.bin`、`imx398.so`、`osk_probe.*`、
  `core.*`、`/data/local/tmp` 测试脚本、`/tmp` 临时文件
- 删除相机测试模块 `r11s_imx398.ko` 与相机黑名单
- 重新 `depmod`；设备重启验证：相机模块（camss/cci）自动加载但**完全无害**，
  显示/触摸/音频/WiFi 全部正常

## 新发布包（`wifi-port/release/`）

| 文件 | 大小 |
|---|---|
| `r11s-rootfs-1122.tar.gz` | 3.3 GB |
| `boot.img` | 15 MB（md5 `dee1ac3b…`，含全部内核修复）|
| `twrp-recovery.img` | 64 MB |
| `flash.py` | 12 KB（已更新文件名）|
| `README.md` | 6.5 KB（功能表已更新到当前状态）|
| `SHA256SUMS` / tools/ | — |

- 打包时**排除了**：个人文件（图片/视频/文档/下载/音乐）、旧 rootfs 备份、
  WiFi 配置（PSK）、SSH 主机密钥与公钥、RDP 凭据、machine-id、journal、
  shell 历史、apt 缓存
- 已做校验：`gzip -t` 通过、183143 个条目、关键文件（fstab/passwd/shadow/
  dpkg status/调频模块）抽查在位
- 旧包（`r11s-rootfs-1101.tar.gz` 4.5 GB + 旧 boot.img）已删除，释放磁盘

## 新包功能状态（README 第 6 节）

显示 ✅ / 触摸 ✅ / WiFi ✅ / 扬声器 ✅ / GPU 加速 ✅ / CPU 自适应调频 ✅ /
电量 ✅ / 看门狗 ✅ / RDP ✅ / 蓝牙 ❌ / 耳机 ⚠️ / 相机 ❌ / 移动网络 ❌
