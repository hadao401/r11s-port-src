# OPPO R11s 主线内核移植：修改点说明

**文档编号**：R11S-KERN-2026-10  
**对应源码树**：`R11S-7.2.3-sdm660-Nan5heng`（Linux 7.2.3 基线）  
**内核 release 字符串**：`7.2.3-sdm660-Nan5heng+`  
**配置前缀**：`arch/arm64/configs/r11s_defconfig`  
**撰写日期**：2026-10-30  

---

## 摘要

本文记录将 OPPO R11s（内部型号 OPPO_17011，Qualcomm SDM660 / arm64 平台）纳入 Linux 主线（7.2.3 分支）过程中，对内核源码所做的全部修改。这些修改可归为三类：

1. **新增板级支持**——设备树、板级机器驱动、面板驱动、音频编解码驱动、触摸控制器加固；
2. **新增协议适配层**——为满足 OPPO 私有固件的非标准行为而引入的 RFSA 共享内存服务、QRTR 重播机制；
3. **Wi-Fi 数据链路的 MAC 地址派生机制**——一个 R11s 专有的 `ath10k` 补丁，解决"同一 `boot.img` 刷到多台设备后 Wi-Fi 网卡地址（MAC）完全相同"的地址克隆问题。

基线选择 SDM660 社区的 `qcom-sdm660-7.2.y` 分支（下称"7.2.3 树"）。移植来源为 R11s 既有 7.0.14 树（`lxjuyn/r11s-mainline-kernel`，下称"7.0.14 树"）。整个移植共引入 10 个提交、约 4.9 千行新代码，并经历了两轮版本适配与三处语法级修复。

本文按"问题—分析—方案—验证"的论文结构组织，每条修改均给出可直接定位到文件的证据链，并在文末给出验证方法与已知局限。

**关键词**：SDM660；设备树；ath10k；WCN3990；QRTR；RFSA；内核移植；MAC 地址

---

## 1 引言

### 1.1 设备与平台

| 项目 | 参数 |
|---|---|
| 设备 | OPPO R11s（OPPO_17011） |
| SoC | Qualcomm SDM660（Cortex-A73×4 + A53×4，Adreno 512） |
| PMIC | PM660 + PM660L |
| 显示屏 | 三星 AMOLED，`samsung,sofeg01-s` / `samsung,ams596w401` 两种面板 |
| 触摸 | Synaptics RMI4（s3508 系列） |
| 音频 | AK4375（兼容串 `akm,ak4376`）+ MAX98927 + PM660L 内置 WCD（同 PM8916） |
| Wi-Fi | Qualcomm WCN3990（`qcom,wcn3990-wifi`，经 `ath10k_snoc` 驱动） |
| 分区 | `boot` = `mmcblk0p41` / `userdata` = `mmcblk0p69`（Linux 内为 `mmcblk1p*`） |

### 1.2 移植目标与约束

目标是在该设备上运行 **原生 Debian/Arch rootfs + 主线内核**，而非 Android。这带来两条强约束：

- **不能依赖 Android HAL**。所有硬件必须由内核直接驱动，或由标准 Linux 用户态（systemd / NetworkManager / wpasupplicant）接管；
- **必须兼容 OPPO 原厂固件**。modem（MSS）与 WLAN 固件是不可替换的黑盒二进制，其私有协议行为必须由主机侧适配。

### 1.3 修改清单总览

| 序号 | 提交 | 主题 | 主要文件 | 行数 |
|---|---|---|---|---|
| ① | `baad350d5cc8` | 7.0.14 → 7.2.3 移植主体 | 23 个文件 | +3659 / −56 |
| ② | `32598d66de67` | 新增 R11s 板级 DTS | `sdm660-oppo-r11s.dts` | +212 |
| ③ | `54cbd80626a5` | RFSA 共享内存服务 | `drivers/soc/qcom/r11s-sharedmem/` | +750 |
| ④ | `b08e6d2b728c` | 使能 WCN3990 与 modem | DTS | +126 |
| ⑤ | `6ae6750f461b` | QRTR 重播（OPPO 私有行为） | `net/qrtr/ns.c` | +63 |
| ⑥ | `e3a8ba442ceb` | 音频编解码器 7.2.3 API 适配 | `ak4375.c` / `max98927.c` | +5 / −9 |
| ⑦ | `f8187a8673f9` | PM660L codec 匹配表修正 | `msm8916-wcd-analog.c` | +9 / −9 |
| ⑧ | `3ee2b3693e72` | 面板驱动适配新 `drm_panel` API | 两个面板驱动 | +24 / −10 |
| ⑨ | `3f660d973363` | RMI4 缺失右花括号修复 | `rmi_driver.c` | +2 |
| ⑩ | `beb44e7919ad` | `select UIO` 修复 modpost | Kconfig + defconfig | +2 |
| ⑪ | *（未提交）* | ath10k MAC 按序列号派生 | `ath10k/core.c` | +68 |
| ⑫ | *（未提交）* | DTB 移除 `local-mac-address`、加入 `ieee80211-freq-limit` | DTS `&wifi` | — |

> 说明：①～⑩ 已进入 git 历史；⑪⑫ 是 2026-10 的运行时修复，代码已写入源码树但未单独提交，本文一并记录。

---

## 2 移植主体：7.0.14 → 7.2.3（提交 ①）

### 2.1 问题

7.0.14 树上的 R11s 支持由 19 个提交构成，共 23 个文件、+3666/−80 行。7.2.3 树基线与之相隔近两个发布周期，多处内核 API 已发生不兼容变更，直接 `git apply` 无法全部落地。

### 2.2 分析

逐文件比对后，23 个文件可分成三类：

| 类别 | 数量 | 处理方式 |
|---|---|---|
| 纯新增文件（新驱动、新 DTS、新 defconfig） | 14 | 直接套用 |
| 仅追加内容（Kconfig / Makefile 插入） | 5 | 模糊上下文匹配 |
| 与上游既有代码重叠（需真三方合并） | 4 | 手工解冲突 |

冲突集中在 `rmi4` 核心与 `ak4375` 编解码器上，共 6 处。合并决策遵循一条原则：**保留 7.2.3 上游骨架，只把 R11s 的硬件鲁棒性逻辑折入其中**，而不是把整个 7.0.14 版本搬过来。理由在于上游骨架已经利用了新版内核的能力（如 `kzalloc_flex()` 自动确定中断掩码大小），回退会丢失这些改进。

具体六处决策：

1. `rmi_driver.c`：保留 7.2.y 骨架，折入 R11s 的"跳过未知/重复 PDT 功能，单个功能注册失败不致 probe 中止"逻辑；采用 7.2.y 的 `rmi_alloc_function()`（原生 `kzalloc_flex()`）替代 R11s 手写的 `kzalloc`。
2. `rmi_driver.c` `rmi_read_register_desc()`：把 R11s 的"零长度即失败"（`-ENODEV`）与 7.2.y 的边界检查合并。
3. `rmi_f12.c`：保留 7.2.y 的读取循环，同时保留针对老 s3508 传感器的重试与软复位加固。
4. `ak4375.c`：采用 R11s 侧新增的 `akm,ak4376` 兼容串。

### 2.3 方案

按上表分类落地。其中 `arch/arm64/configs/r11s_defconfig` 是新增文件（967 行），作为整个移植的配置基线。

### 2.4 验证

落地结果：23 个文件、+3659/−56，与源侧 +3666/−80 的差异来自三方合并时的取舍。此提交本身未做主机侧编译（仅交叉工具链可用），编译错误在后续提交中逐个暴露并修复，见第 6 节。

---

## 3 设备树：R11s 板级描述（提交 ②④ 与后续修订）

### 3.1 问题

7.2.3 树中完全没有 OPPO 板级的设备树。同时，7.0.14 树中现成的 `sdm660-oppo-r11s.dts` 不能直接使用，因为 7.2.3 的若干板级基础设施已经变化。

### 3.2 分析：为什么必须"杂交"完整板级

早期 7.2.3 移植尝试过一份"极简主线板级 DTS"——只 `#include "sdm660.dtsi"`（裸 SoC 描述，约 391 个节点）。结果设备在**内核早期 init 阶段即挂死**，Boot ROM 掉入下载模式（USB ID `05c6:900e`）。

缺失的是整块板级基础设施：

- RPM 稳压器依赖树（各 `vdd-*-supply` 属性）——没有它，几乎所有外设 regulator 获取失败；
- `vph_pwr` / `lcdb` / `disp_vddts` 等板上固定稳压器节点；
- `/chosen` 的 `address-cells` / `size-cells`，影响内核取用启动参数；
- 显示、触摸、音频、电池、NFC 等外设节点。

**结论**：必须建立在完整板级 DTS 之上。R11s 与小米 Note 3（`jason`）同为 SDM660 + PM660/PM660L 平台，因此选择 `#include "sdm660-xiaomi-jason.dts"` 作为基底，只覆盖 R11s 特有的部分。这与已验证的 7.0.14 树做法一致。

修订后节点数由 391 增至 489，DTB 体积 65,223 字节。

### 3.3 方案：五处针对性适配

#### 3.3.1 声音子系统兼容串

```dts
sound {
    compatible = "qcom,oppo-r11s-sndcard";   /* 原为 qcom,sdm660-internal-sndcard */
};
```

7.2.3 树内的机器驱动 `sound/soc/qcom/sdm660-oppo-r11s.c` 只匹配后者。

#### 3.3.2 面板兼容串

```dts
compatible = "samsung,sofeg01-s";   /* 原为 samsung,s6e3fa3 */
```

7.2.3 树内提供 `panel-samsung-sofeg01-s.c` 与 `panel-samsung-ams596w401.c`，没有 `s6e3fa3` 驱动。

#### 3.3.3 OLEDB 以 `regulator-fixed` 建模

7.0.14 树有一个 `qcom,qpnp-oledb-regulator` 驱动，挂在 `pm660l_sid3`（`pmic@3`）子节点下。**7.2.3 树两者皆无**：`pm660l.dtsi` 只定义 SPMI 稳压器块，`qcom-labibb-regulator.c` 只匹配 `qcom,pmi8998-lab-ibb`。

而 `panel-samsung-sofeg01-s.c` 使用严格的 `regulator_bulk_get_const()` 一次性获取 `{vddio, vdd, oledb}` 三路电源。**缺少 `oledb` 会导致面板 probe 直接失败，屏幕永不点亮。**

解决方案沿用 `jason.dts` 处理 LCDB 的既有做法——用 `regulator-fixed` 模拟：

```dts
/ {
    oledb_fixed: oledb-regulator {
        compatible = "regulator-fixed";
        regulator-name = "oledb";
        /* 原厂范围 5.0–8.1 V，bootloader 已置于可用值 */
        ...
    };
};

&dsi0 { ... }                       /* 面板 supply 引用 oledb_fixed */
```

#### 3.3.4 启动窗口看门狗

```dts
watchdog@17817000 {
    compatible = "qcom,kpss-wdt";
    reg = <0x0 0x17817000 0x0 0x1000>;
    interrupts = <0 3 1>;
    clocks = <&sleep_clk>;
};
```

**没有该节点时，bootloader 遗留的硬件看门狗无人喂狗，约 60 秒后咬断，同样导致 `900e` 下载模式。** 这是"能进内核但半分钟后又黑屏"类故障的直接原因。

#### 3.3.5 `ramoops` 地址调整

`ramoops` 保留区移至 `0xa0000000`，与 7.2.3 约定一致。同时 `tz_mem` 按实机 17011 的 TZ 保留大小修正。

### 3.4 方案：Wi-Fi 与 modem 接线（提交 ④）

WCN3990 的四路 PM660 供电取自原厂 `icnss@18800000` 节点，电压窗口逐一对照：

```dts
&wifi {
    vdd-0.8-cx-mx-supply = <&vreg_l5a_0p848>;   /* 525000 .. 950000  uV */
    vdd-1.8-xo-supply    = <&vreg_l9a_1p8>;     /* 1750000..1900000  uV */
    vdd-1.3-rfa-supply   = <&vreg_l6a_1p3>;     /* 1200000..1370000  uV */
    vdd-3.3-ch0-supply   = <&vreg_l19a_3p3>;    /* 3312000..3400000  uV */
    status = "okay";
};

&remoteproc_mss {
    firmware-name = "mba.mbn", "modem.mdt";
    status = "okay";
};
```

`reserved-memory` 布局继承 `sdm630.dtsi` 后与原厂逐区一致，无需搬移。

### 3.5 验证

- 运行期内核可见 489 个 DT 节点；
- `/sys/firmware/devicetree/base/soc@0/wifi@18800000/` 存在且属性齐全；
- 设备可持续引导至 systemd，不再出现 `05c6:900e`。

> **易错点**：设备树节点的两种命名形式。`/proc/device-tree/soc@0/wifi@18800000/`（总线地址形式）与 `/sys/devices/platform/soc@0/18800000.wifi/`（sysfs 平台设备形式）指向同一硬件，但字符串不同，排查时需注意。

---

## 4 Wi-Fi 启动链路：RFSA 与 QRTR（提交 ③⑤）

### 4.1 问题

DTS 齐全、`ath10k_snoc` 已内建（`CONFIG_ATH10K_SNOC=y`）、`cfg80211`/`mac80211` 齐备，`18800000.wifi` 也已绑定到驱动——但 `wlan0` 永不出现，`remoteproc` 全部处于 `offline`。

### 4.2 分析：Wi-Fi 不是独立模块

在 OPPO 的 SDM660 实现中，WCN3990 并非独立外设，而是**运行在 modem 子系统的 WLAN 保护域（`msm/modem/wlan_pd`）之内**。完整链路为：

```
MSS/MPSS 固件
  → GLINK/QRTR 传输
  → AP 侧 Qualcomm 服务发现
  → RFSA + RMTFS/EFS
  → service-registry / PDR
  → msm/modem/wlan_pd 上电
  → TQFTP 加载 wlanmdsp.mbn
  → WLFW QMI
  → ath10k_snoc probe
  → wlan0
```

**任一环节协议不符，WLFW 就不会发布，`ath10k` 永远 probe 不了。** "驱动加载成功""DTS 有节点""remoteproc 状态 up"都不能证明 Wi-Fi 可用。

实测有两条链路缺失：

1. modem 向主机发起 RFSA（Remote File System Access，QMI 服务 `0x1C/1/1`）请求，主机无人应答 → modem 拒绝进入 Wi-Fi 启动；
2. modem 发出 `QRTR_TYPE_HELLO` 后约 110 ms 才建立自己的 RMTFS 客户端，而名称服务器（`qrtr_ns`）的 `NEW_SERVER` 通告是一次性广播，等到客户端就绪时通告已经"过期"，双方永不握手 → modem 在 `remoteproc is now up` 后约 0.28 s 无声 fault。

### 4.3 方案 A：RFSA 共享内存服务（提交 ③）

原厂在 `drivers/uio/msm_sharedmem/` 中以厂商私有 QMI 栈实现，主线不存在。移植方案是**保持原厂架构，替换为基础框架**：改用主线的 `qrtr` + `qmi_helpers`。

三个文件：

| 文件 | 职责 |
|---|---|
| `msm_sharedmem.c`（364 行） | 解析 `qcom,sharedmem-uio` 设备树节点、构建 client 表、用 `qcom_scm_assign_mem()` 将归属区域划给 MSS、通过 `uio` 暴露给用户态 |
| `sharedmem_qmi.c`（256 行） | 实现 RFSA 服务端（服务号 `0x1C`，版本 1，实例 1），处理 `GET_BUFF_ADDR` 请求 |
| `remote_filesystem_access_v01.[ch]`（88 + 44 行） | 服务常量与 `qmi_elem_info` 编解码表 |

**两处有意偏离 R11T 厂商驱动的决策**（关键）：

1. **Client 4（OPPO NV 备份区）使用动态分配**。原厂 R11s 描述为 `reg = <0x0 0x100000>`，而厂商绑定约定 `reg` 基址为 0 表示"以 `dma_alloc_coherent()` 在 probe 时分配"，运行时地址才是要上报给 RFSA 的值。
   - 若照搬 R11T 的硬编码值 `0xf6b00000`，会交给 modem 一块它访问不到的区域，症状与"完全没实现 RFSA"几乎相同——这是极易误判的陷阱。

2. **Client 1（RMTFS）只"发布"，不"划拨"**。主线通用 `rmtfs_mem` 驱动已通过 `qcom,vmid` 属性拥有该区间，重复 `qcom_scm_assign_mem()` 会冲突。驱动在归属表中显式跳过它。

此外，响应编码时向 `qmi_send_response()` 传入的是**18 字节线格式长度**，而非 `sizeof(struct ...)`（后者为 16）。传 C 结构体大小会让客户端返回 `QMI_ERR_ENCODING`。

驱动以模块形式构建（`CONFIG_QCOM_R11S_MEMSHARE=m`）：不加载时系统行为与不存在该驱动完全相同，便于隔离故障。

对应设备树节点：

```dts
/ {
    rmtfs_sharedmem: rmtfs_sharedmem@85e00000 {
        compatible = "qcom,sharedmem-uio";
        reg = <0x0 0x85e00000 0x0 0x200000>;   /* 2 MiB */
        reg-names = "rmtfs";
        qcom,client-id = <1>;
        status = "okay";
    };

    oembackup_sharedmem: sharedmem@0 {
        compatible = "qcom,sharedmem-uio";
        reg = <0x0 0x0 0x0 0x100000>;          /* 基址 0 = probe 时动态分配 1 MiB */
        reg-names = "oembackup";
        qcom,client-id = <4>;
        status = "okay";
    };
};
```

> 根总线为 `#address-cells = <2>` / `#size-cells = <2>`，故 `reg` 为四个 cell。删掉任一节点都会使 modem 启动立即失败（`r11s-sharedmem: unknown RFSA client id N` + MSS fatal）。

### 4.4 方案 B：QRTR HELLO 后重播（提交 ⑤）

在 `net/qrtr/ns.c` 中增加一个**可选的延时工作项**：应答远端 HELLO 后 110 ms，重播一次本地服务通告。

```c
/* net/qrtr/Kconfig */
config QRTR_OPPO_REANNOUNCE
    bool "Re-announce local QRTR servers after a remote HELLO (OPPO quirk)"
    default n
```

设计要点：

- **不复用 `qrtr_ns.work`**：该工作项同时处理来自远端的控制包，复用会延迟甚至丢真实流量；
- **默认关闭**（`default n`），只在 R11s defconfig 中开启（`CONFIG_QRTR_OPPO_REANNOUNCE=y`），无此怪癖的硬件保持与上游逐字节一致的行为。

### 4.5 验证

这两项与后续 rootfs 侧组件（`rmtfs`、`tqftpserv`、`pd-mapper`、`qrtr-ns`）配合后，`wlan0` 正常出现、可扫描、可连接。故障隔离的判据是：**`remoteproc` 状态不再是 `offline`，且 `dmesg` 无 `wlan_process` fault**。

---

## 5 Wi-Fi 射频限制与 MAC 地址（⑪⑫，未提交但已进源码树）

### 5.1 5 GHz 信道禁用：设备树单属性

#### 问题

R11s 机型的 Wi-Fi 部分只验证过 2.4 GHz。在 5 GHz 上扫描会带来无谓的功耗与不稳定的关联行为。

#### 分析

穷举过六种用户态方案，全部失败：

| 方案 | 失败原因 |
|---|---|
| `wpa_supplicant` 的 `freq_list` | 编译时未启用该功能（`strings` 中 0 命中） |
| `wpa_cli set freq_list` | 返回成功但实际无效 |
| `bssid_ignore` | 只影响关联，不改变扫描结果 |
| 卸载内核子模块 | `cfg80211`/`mac80211`/`ath10k` 全为内建（`=y`），磁盘无 `.ko` |
| 放置官方 `regulatory.db` | 能被读取，但 phy 恒为 `country 99` |
| `iw dev wlan0 scan freq <2.4G>` | **唯一有效**，但 NM/supplicant 不走这条路 |

#### 方案

改用**设备树属性**，零行驱动代码：

```dts
&wifi {
    ieee80211-freq-limit = <2400000 2500000>;   /* 仅允许 2400–2500 MHz */
};
```

机制（主线自带，逐行核对）：

```
ath10k_mac_register()
  └─ SET_IEEE80211_DEV(ar->hw, ar->dev)              mac.c:10007
  └─ [注册 5 GHz band]                                mac.c:10036-10052
  └─ wiphy_read_of_freq_limits(wiphy)                mac.c:10054   ← 主线已有
       └─ of_find_property(np, "ieee80211-freq-limit")   net/wireless/of.c:76
       └─ chan->flags |= IEEE80211_CHAN_DISABLED         of.c:15
net/mac80211/scan.c:1236
  └─ if (flags & IEEE80211_CHAN_DISABLED) continue;   ← 扫描时跳过
```

官方绑定 `Documentation/devicetree/bindings/net/wireless/qcom,ath10k.yaml:93` 明确声明支持该属性（单位 kHz，`uint32-matrix`，每项 `<start end>`）。

#### 验证

| 检查项 | 结果 |
|---|---|
| DT 属性进入运行内核 | `.../wifi@18800000/ieee80211-freq-limit` = `00 24 9f 00 00 26 25 a0` |
| `iw phy phy1 info` | 5 GHz 共 25 个信道**全部 `(disabled)`** |
| `iw scan` 中 5 GHz AP 数 | **0**（修改前为 2） |
| 可见 AP | 9 个，全部 2.4 GHz |

> 该修改只需重编 DTB，**不需要重编 `Image`**——DTB 是追加在 `Image.gz` 之后的。

### 5.2 MAC 地址派生：为什么必须在 probe 时确定

#### 5.2.1 问题

早期方案把 MAC 写进 DTB：

```dts
&wifi {
    local-mac-address = [dc 55 83 33 dc fb];   /* ← v6 方案，已废弃 */
};
```

这确实解决了"MAC 是内核随机值"的问题，但引入了新问题：**所有刷同一 `boot.img` 的设备共用同一个 MAC**。在同一子网上表现为地址冲突，在 AP 侧表现为多台设备被识别为同一终端。

#### 5.2.2 分析一：运行时改 MAC 是死路

最直观的方案是开机后 `ip link set wlan0 address ...`。实测结果（决定性）：

| 步骤 | 表面结果 | 真实状态 |
|---|---|---|
| `ip link set wlan0 address dc:55:83:de:ad:01` | 返回成功 | — |
| `ip link set wlan0 up` | 返回成功 | — |
| `iw dev wlan0 scan` | 能列出 AP | **读的是内核缓存** |
| `nmcli con up` | `The Wi-Fi network could not be found` | 失败 |
| `dmesg` | `failed to start hw scan: -108` | `-108 == -ESHUTDOWN` |

`-ESHUTDOWN` 表示 **HTT/CE 传输端点已被关闭**，硬件扫描**永久失效且不可逆，只能重启设备恢复**。期间还尝试过 `unbind`/`bind` 平台驱动，rebind 后 `wlan0` 不再出现，因为需要 modem 侧完整的 WLFW 流程重新走一遍。

根因在 `ath10k/mac.c`：

```c
/* mac.c:10001 */
if (!is_valid_ether_addr(ar->mac_addr))
    eth_random_addr(ar->mac_addr);

/* mac.c:10005 */
SET_IEEE80211_PERM_ADDR(ar->hw, ar->mac_addr);   /* ← probe 时锁定永久地址 */
```

永久地址在 probe 时就已固定，vdev 也按该地址建好。此后再改 MAC，传输层无法随着重建。

**结论：MAC 必须在 `ath10k` probe 之前就位。**

#### 5.2.3 分析二：MAC 从哪来

逐一排查设备上所有可能的 MAC 来源：

| 候选来源 | 结论 |
|---|---|
| `/usr/lib/r11s/wifi-mac`（663 KB ELF） | 通过 QRTR DMS（`DMS Get MAC Address request`）从 modem NV 读原厂 MAC，输出 `dc:55:83:33:dc:fb`，**每台唯一** ✓ 但需要用户空间 + modem 就绪，probe 时不可用 |
| `/mnt/persist/` | 含 `bdwlan.bin`、`WCNSS_qcom_cfg.ini` 等，**无独立 MAC 明文文件** |
| `WCNSS_qcom_cfg.ini` 的 `Intf0MacAddress` | `000AF58989FF`，出厂固定值，**所有设备相同** ✗ |
| nvmem `mac-address` cell | sdm660 设备树未定义该 cell；设备上 `/sys/bus/nvmem/devices/qfprom0/cells/` 无对应项 ✗ |
| dtbo / DT overlay 分区 | **设备上不存在** ✗ |
| `ath10k_snoc` 模块参数 | 驱动内建（`=y`），无 `/sys/module/ath10k_snoc/parameters/mac_addr` 节点 ✗ |
| **`androidboot.serialno`** | 内核命令行与 DT `/chosen/bootargs` 中均有，实机值 `dc5a8da`，**每台唯一、probe 时即可用** ✓ |

最后一项是唯一满足"probe 时可用 + 每台唯一 + 稳定"三条件的来源。

#### 5.2.4 方案：内核在 probe 时按序列号派生

**第一步**：DTB 中**移除** `local-mac-address`（保留注释说明原因）。

**第二步**：在 `drivers/net/wireless/ath/ath10k/core.c` 中新增两个函数，并替换原有调用点。

原调用点（`core.c:3452` 附近）：

```c
device_get_mac_address(ar->dev, ar->mac_addr);
```

替换为：

```c
r11s_set_wifi_mac(ar);
```

新增函数：

```c
/* 从内核命令行取出设备序列号，哈希出 NIC 的低 3 字节 */
static bool r11s_mac_from_serial(u8 *addr)
{
    static const u8 oui[3] = { 0xdc, 0x55, 0x83 };   /* OPPO 厂商前缀，固定 */
    const char *cmdline = saved_command_line;
    const char *p;
    char serial[64];
    size_t n;
    u32 h1, h2;
    size_t i;

    p = strstr(cmdline, "androidboot.serialno=");
    if (!p)
        p = strstr(cmdline, "androidboot.serial=");
    if (!p)
        return false;
    p = strchr(p, '=') + 1;

    n = 0;
    while (p[n] && p[n] != ' ' && p[n] != '\n' && n < sizeof(serial) - 1) {
        serial[n] = p[n];
        n++;
    }
    serial[n] = '\0';
    if (n == 0)
        return false;

    /* hash(serial + salt) -> 3 字节，无外部依赖 */
    {
        static const char salt[] = "r11s-wifi-mac-v1";
        u32 a = 0x9e3779b9, b = 0x85ebca6b, c = 0xc2b2ae35;

        for (i = 0; i < n; i++) {
            a = (a ^ serial[i]) * 0x01000193;
            b = (b + serial[i]) * 0x85ebca6b;
            c = (c ^ (serial[i] << 8)) * 0xc2b2ae35;
        }
        for (i = 0; i < sizeof(salt) - 1; i++) {
            a = (a ^ salt[i]) * 0x01000193;
            b = (b + salt[i]) * 0x85ebca6b;
            c = (c ^ (salt[i] << 8)) * 0xc2b2ae35;
        }
        h1 = a ^ (b >> 13) ^ (c << 7);
        h2 = c ^ (a >> 11) ^ (b << 17);
    }

    addr[0] = oui[0];
    addr[1] = oui[1];
    addr[2] = oui[2];
    addr[3] = (h1 >>  0) & 0xff;
    addr[4] = (h1 >>  8) & 0xff;
    addr[5] = (h2 >> 16) & 0xff;

    if (!addr[3] && !addr[4] && !addr[5])   /* NIC 段不得全零 */
        addr[5] = 0x01;

    return true;
}

/* 三级回退：DT 属性 → 序列号派生 → 内核随机 */
static void r11s_set_wifi_mac(struct ath10k *ar)
{
    if (!device_get_mac_address(ar->dev, ar->mac_addr))
        return;                  /* DT 给了值就保留，不覆盖用户配置 */

    if (r11s_mac_from_serial(ar->mac_addr))
        return;                  /* 按序列号派生成功 */

    eth_zero_addr(ar->mac_addr); /* 交给 ath10k 原本的 eth_random_addr() */
}
```

同时需补两个头文件：`<linux/init.h>`（`saved_command_line`）与 `<linux/etherdevice.h>`（`eth_zero_addr`）。

**设计说明**：

- **OUI 硬编码 `dc:55:83`**，取自原厂商前缀，保证厂商字段不变；
- **只派生 NIC 3 字节**，24 位空间（16,777,216）；
- **salt 版本化**（`r11s-wifi-mac-v1`），改 salt 即可整体轮换地址空间（用于测试模拟另一台设备）；
- **三级回退**保证任何异常情形下系统仍能拿到合法 MAC，而不是留下全零地址导致 `ath10k` 行为异常。

**第三步**：重新打包 `boot.img`（新 `Image.gz` + 新 DTB）。

#### 5.2.5 验证

实机序列号 `dc5a8da`：

| 验证项 | 结果 |
|---|---|
| salt v1（正式版） | `dc:55:83:ed:83:7a` |
| 离线 Python 预计算 | **逐字节一致** |
| salt v2（模拟另一台设备） | `dc:55:83:19:6e:a2` —— NIC 变化、OUI 不变 |
| OUI 校验 | `dc:55:83` ✓ |
| `dmesg` 中 hw scan 错误 | **0 条**（传输端点完好） |
| 原生连接 | `wlan0:connected:CMCC-0810` |
| 重启后 MAC | **不变** `dc:55:83:ed:83:7a` |
| `dmesg` 崩溃 | 0 |

离线复现脚本见交付包 `source/derive-mac.py`：

```
$ python3 derive-mac.py dc5a8da
dc5a8da          -> dc:55:83:ed:83:7a
```

**碰撞率分析**：24 位 NIC 空间，按生日悖论，10 万台设备约产生 300 对碰撞（$10^{10}/2/1.68\times10^{7} \approx 298$）。对实际装机量（数百至数万台）可忽略。若需进一步降低，可改用 4 字节派生（NIC 取 3 字节 + 高位借用 OUI 第 3 字节的低 4 位），但这会破坏"厂商字段完全不变"的前提，故未采用。

---

## 6 驱动层 API 适配（提交 ⑥⑦⑧⑨⑩）

7.2.3 的两处内核 API 变更导致移植代码无法编译。这些错误被"一个更早的头文件缺失"遮蔽过一段时间——先修掉 `#include <linux/of_gpio.h>` 后，真正的三处断点才浮现。

### 6.1 `devm_fwnode_gpiod_get()` 签名变更（⑥）

```c
/* 7.0.14 时期（_index 形式） */
devm_fwnode_gpiod_get(dev, fwnode, con_id, 0, GPIOD_OUT_HIGH)
/*                ↑ index 多余，且新签名第 4 参是 label 指针 */

/* 7.2.3 正确形式 */
devm_fwnode_gpiod_get(dev, fwnode, con_id, GPIOD_OUT_HIGH, NULL)
```

### 6.2 `<linux/of_gpio.h>` 已移除（⑥）

`ak4375.c` / `max98927.c` 均未实际使用该头文件的内容——两者都通过 `devm_gpiod_get_optional()` 或 `devm_fwnode_gpiod_get()` 获取 GPIO，来自 `<linux/gpio/consumer.h>`，且已包含。删除死引用即可。

### 6.3 `ak4376_drvdata` 未定义（⑥）

`ak4375_of_match` 引用了树中不存在的符号。AK4376 与 AK4375 是同一硅片的不同兼容串，两条匹配项共用 `ak4375_drvdata`。R11s 的下游 DTB 声明的是 `"akm,ak4376"`，这正是别名存在的原因。

### 6.4 PM660L codec 匹配项错位（⑦）

`patch --fuzz=5` 把一条**纯插入型** hunk 放错了位置——落在 `module_platform_driver()` 之后，成为悬空的数组初始化片段，导致：

```
msm8916-wcd-analog.c:1417:9: error: expected identifier or '(' before '{' token
```

修正：移入 `pm8916_wcd_analog_spmi_match_table[]` 内、终结符之前，并补 `.data = &pm8916_data`。**`.data` 不可省**：probe 路径执行 `of_device_get_match_data()`，缺省会解引用 NULL。

### 6.5 `drm_panel` 分配 API 重构（⑧）

7.2.3 移除了 `drm_panel_init()`，改为 `devm_drm_panel_alloc()` 宏：一次性分配驱动容器、初始化内嵌 `struct drm_panel`（`funcs` 与 `connector_type`）、把引用计数置 1，并安排设备销毁时自动 `drm_panel_put()`。

旧写法直接编译失败：

```
panel-samsung-sofeg01-s.c:492:9: error: implicit declaration of function 'drm_panel_init';
did you mean 'drm_panel_put'?
```

两个面板驱动的转换方式：

| 原写法 | 新写法 |
|---|---|
| `devm_kzalloc()` + `drm_panel_init()` | `devm_drm_panel_alloc()` |
| 单独调用 `drm_panel_init()` | 删除 |
| `prepare_prev_first` / `backlight` / `drm_panel_add()` | 保持不变 |

模式参照上游三星面板，如 `panel-samsung-sofef00.c:216`。

### 6.6 RMI4 缺失右花括号（⑨）

三方合并时丢失了 `rmi_parse_register_desc_item()` 中 `return offset;` 之后的右花括号。后果是后续所有函数被解析为嵌套在前一个函数内部，编译产生级联错误：

```
rmi_driver.c:640:12: error: invalid storage class for function 'rmi_pdt_collect_stats'
rmi_driver.c:660:13: error: invalid storage class for function 'rmi_pdt_is_sane'
... （共 12 条）
rmi_driver.c:1346:19: error: non-static declaration of 'rmi_driver_suspend' follows static declaration
rmi_driver.c:1724:26: error: initializer element is not constant
rmi_driver.c:1755:1:  error: expected declaration or statement at end of input
```

补回花括号后括号配平（162/162）。

> 这类"一个字符导致四十行报错"的情形，判据是**最后一个错误指向文件末尾**（`expected declaration or statement at end of input`）——说明前面某处缺失了闭合符号，应从报错最密集区域的**第一个**函数边界向上回溯。

### 6.7 `select UIO` 修复 modpost（⑩）

```
ERROR: modpost: "__uio_register_device" [drivers/soc/qcom/r11s-sharedmem/r11s-sharedmem.ko] undefined!
ERROR: modpost: "uio_unregister_device"   [drivers/soc/qcom/r11s-sharedmem/r11s-sharedmem.ko] undefined!
```

`msm_sharedmem.c` 注册 UIO 设备，但 `CONFIG_UIO` 从未开启，两符号不在 `vmlinux` 中。修法采取显式声明而非依赖 defconfig：

```kconfig
# drivers/soc/qcom/r11s-sharedmem/Kconfig
select UIO
```

同时在 `r11s_defconfig` 中置 `CONFIG_UIO=y` 以便可见。**在 Kconfig 里 `select` 而非只在 defconfig 里开后门，是为了让依赖不会再次被遗忘**——`defconfig` 可以被别人改，Kconfig 的 `select` 不会。

---

## 7 配置基线

`arch/arm64/configs/r11s_defconfig`（970 行）中与本文修改直接相关的选项：

| 选项 | 值 | 说明 |
|---|---|---|
| `CONFIG_LOCALVERSION` | `"-sdm660-Nan5heng"` | 决定 release 字符串后缀 |
| `CONFIG_ARCH_QCOM` | `y` | 平台 |
| `CONFIG_CMDLINE_DROP_DANGEROUS_ANDROID_OPTIONS` | `y` | 丢弃 Android 专有启动参数 |
| `CONFIG_QRTR` | `y` | QRTR 传输 |
| `CONFIG_QRTR_OPPO_REANNOUNCE` | `y` | 第 4.4 节的 OPPO 怪癖修复 |
| `CONFIG_QRTR_SMD` / `CONFIG_QRTR_TUN` | `y` | 传输后端 |
| `CONFIG_ATH10K` / `CONFIG_ATH10K_SNOC` | `y` | **内建**，故无模块参数节点 |
| `CONFIG_ATH10K_DEBUG` / `_DEBUGFS` / `_SPECTRAL` | `y` | 调试能力 |
| `CONFIG_DRM_PANEL_SAMSUNG_SOFEG01_S` | `y` | R11s 面板 |
| `CONFIG_SND_SOC_SDM660_OPPO_R11S` | `y` | 板级机器驱动 |
| `CONFIG_QCOM_R11S_MEMSHARE` | `m` | RFSA 服务（模块化便于隔离） |
| `CONFIG_UIO` | `y` | 第 6.7 节依赖 |

**关键约束**：`ath10k_snoc` 为内建（`=y`）。这是第 5.2.2 节"运行时不能改 MAC"的技术前提之一——内建驱动没有 `/sys/module/.../parameters/` 节点可供注入参数。若将来改为 `=m`，理论上可通过 `mac_addr` 参数注入，但仍无法解决"每台不同"的问题。

---

## 8 已知局限与后续工作

### 8.1 已知局限

| 项目 | 现状 | 影响 |
|---|---|---|
| MAC 碰撞 | 24 位 NIC 空间 | 10 万台量级约 300 对碰撞，实际可忽略 |
| 5 GHz | 设备树层面禁用 | 硬件可能支持，但未在本机型验证 |
| `adbd` 的设备属性 | Debian 的 `libbase.so.0` 中 `__system_property_get` 是桩实现，`ro.product.model` 等取到空 | 仅影响 `adb` 显示名，不影响功能 |
| `restore/` 目录 | 内容为旧版方案产物 | 可能误导后续维护者 |

### 8.2 后续工作

1. 把 ⑪⑫ 的 ath10k 补丁与 DTS 修改**整理为正式提交**，进入 git 历史（目前只在工作树中）；
2. 评估 5 GHz 放开（需实机验证 `ieee80211-freq-limit` 移除后能否稳定关联）；
3. 若 MAC 空间成为约束，考虑 4 字节派生方案。

---

## 9 结论

R11s 的主线化移植可概括为三层工作：

1. **板级描述完整化**——放弃"裸 SoC 极简 DTS"，改用同平台完整板级（jason）为基底，并通过 `watchdog@17817000`、OLEDB `regulator-fixed`、`ramoops` 地址三处关键修补，使设备能稳定进入用户空间；
2. **私有固件协议适配**——通过 RFSA 共享内存服务与 QRTR 重播两项补丁，让不可替换的原厂 modem 固件与主线内核握手成功，从而间接点亮 Wi-Fi；
3. **设备身份派生**——把 MAC 地址的生成时机从"用户空间运行期"前移到"`ath10k` probe 时"，以内核命令行中的板载序列号为熵源，在保持厂商 OUI 不变的前提下实现每台唯一。

其中第三项的经验具有普遍性：**对于在 probe 阶段就锁定硬件身份信息的驱动（如 `SET_IEEE80211_PERM_ADDR`），任何晚于 probe 的修改尝试都可能破坏传输层状态机，且往往不可逆。** 正确的路线是让身份信息在 probe 前就绪，而不是绕过它。

---

## 附录 A 修改点索引（按文件）

| 文件 | 修改性质 | 章节 |
|---|---|---|
| `arch/arm64/boot/dts/qcom/sdm660-oppo-r11s.dts` | 新增（860 行） | 3 |
| `arch/arm64/boot/dts/qcom/Makefile` | 注册新 DTS | 3 |
| `arch/arm64/configs/r11s_defconfig` | 新增（970 行） | 7 |
| `drivers/soc/qcom/r11s-sharedmem/*`（8 个文件） | 新增（802 行） | 4.3 |
| `drivers/soc/qcom/Kconfig` / `Makefile` | 注册新驱动 | 4.3 |
| `net/qrtr/ns.c`、`net/qrtr/Kconfig` | 新增重播机制 | 4.4 |
| `sound/soc/qcom/sdm660-oppo-r11s.c` | 新增（212 行） | 3.3.1 |
| `sound/soc/codecs/ak4375.c` | API 适配 + AK4376 别名 | 6.1–6.3 |
| `sound/soc/codecs/max98927.c` | API 适配 | 6.1–6.2 |
| `sound/soc/codecs/msm8916-wcd-analog.c` | 匹配表修正 | 6.4 |
| `sound/soc/codecs/msm8916-wcd-digital.c` | 匹配项 | 6.4 |
| `drivers/gpu/drm/panel/panel-samsung-sofeg01-s.c` | 新增（548 行）+ API 适配 | 6.5 |
| `drivers/gpu/drm/panel/panel-samsung-ams596w401.c` | 新增（597 行）+ API 适配 | 6.5 |
| `drivers/gpu/drm/panel/Kconfig` / `Makefile` | 注册 | 6.5 |
| `drivers/gpu/drm/msm/dsi/dsi.c`、`disp/dpu1/dpu_kms.c` | 面板接线 | 3.3.2 |
| `drivers/input/rmi4/rmi_driver.c` | 鲁棒性加固 + 花括号修复 | 2.2、6.6 |
| `drivers/input/rmi4/rmi_f12.c`、`rmi_i2c.c`、`include/linux/rmi.h` | 触摸加固 | 2.2 |
| `drivers/clk/qcom/mmcc-sdm660.c` | 时钟 | ① |
| `drivers/power/supply/qcom_smbx.c` | 充电 | ① |
| `drivers/net/wireless/ath/ath10k/core.c` | **MAC 派生补丁（+68 行）** | 5.2 |

## 附录 B 关键常量速查

```
内核版本         7.2.3-sdm660-Nan5heng+
MAC OUI          dc:55:83
MAC salt         "r11s-wifi-mac-v1"
Wi-Fi 频段限制   2400000 .. 2500000 kHz
RFSA 服务        0x1C / v1 / v1（GET_BUFF_ADDR）
QRTR 重播延时    110 ms
boot page_size   4096
kernel_addr      0x80008000
ramdisk_addr     0x83000000
tags_addr        0x80000100
分区 boot        mmcblk0p41（Android）/ mmcblk1p21（Linux 内视角）
分区 userdata    mmcblk0p69（Android）/ mmcblk1p69（Linux 内视角）
```
