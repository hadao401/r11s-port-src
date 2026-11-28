# OPPO R11s (SDM660) — WiFi 移植记录

目标：把参考镜像 `r11s-debian13-rootfs6.sparse.img`（作者：Nan5heng，内核 7.2.3）里已经调通的
WiFi 功能，移植到当前这台设备的 Debian 13 系统（内核 `7.0.14-sdm660+`，rootfs ext4）。

参考系统与当前系统的内核**版本不同**（7.2.3 vs 7.0.14），所以参考镜像里的 `.ko`、`/lib/modules/7.2.3-*`
都不能直接用；需要把「内核模块 + 用户态 + 固件」分别移植。

## 1. 结论：WiFi 走的是「modem(MSS) + ath10k_snoc + WCN3990」链路

不是单纯往 `/lib/firmware` 放几个文件就能好，缺一不可：

| 环节 | 作用 | 落地方式 |
|---|---|---|
| `/usr/lib/firmware/modem/**` | modem 固件（mpss/wlanmdsp/mcfg/mdtime） | 从 `~/firmware.tar.gz` 解出（与参考镜像 md5 一致） |
| `/usr/lib/r11s/{rmtfs,tqftpserv,diag-router,wifi-mac}` | 静态 aarch64 工具（参考镜像自带） | 直接复制 |
| `/usr/lib/r11s/r11s_sharedmem.ko` | RFSA QMI 服务 + memshare + PDR(wlan/fw) 注册 | **用你自己的 7.0.14 内核树编译**（源码见下） |
| `qrtr-smd` 模块 | 把 modem 的 glink IPCRTR 通道接到 qrtr | 关键！不加载它 modem 每 ~40s 自重启一次 |
| `rmtfs_mem` / `qcom_q6v5_mss` | `/dev/qcom_rmtfs_mem*`、`remoteproc0` | 开机模块 |
| `ath10k_core` / `ath10k_snoc` | WCN3990 驱动 | 已在你内核里（模块） |
| wpa_supplicant / iw / wpa_cli / rfkill + libnl 等 | 用户态联网 | 从参考镜像复制（libs 放 `/usr/local/lib/r11s-wpa`） |
| `systemd-networkd` | wlan0 DHCP | 启用 |

## 2. 为什么参考镜像的 `r11s-sharedmem` 不能直接用

参考镜像里是 `7.2.3-sdm660-Nan5heng+` 的模块，vermagic 不匹配，且 7.0.14 与 7.2.3 之间 ABI 有差异。
但你自己的 7.0.14 内核树（`linux-sdm660-oppor11_s`，见 `r11s.tar.gz` 备份）里已经有等价驱动：
`drivers/soc/qcom/qcom_r11t_memshare.c` —— 它包含 RFSA 0x1c/1/1、memshare 0x34/1/1 和
`wlan/fw PDR lookup`，只是要求 DT 里存在 `oppo,r11t-memshare` 节点。

本移植的做法：把该驱动做成**自带 platform_device 注册**的独立模块 `r11s_sharedmem.ko`，
这样不需要改 DTB / 刷 boot 分区。

## 3. 关键坑

1. **qrtr-smd**：modem 起来后 glink 上有 IPCRTR 通道，但没有驱动绑定 → 所有 QMI（rmtfs/RFSA/WLFW）
   都不通，modem 会以 ~40s 为周期自崩溃重启，ath10k 永远等不到 WLFW。
2. **rmtfs carveout 0x85e00000**：DT 里是 `qcom,rmtfs-mem`（`qcom,vmid = <0xf>`）。
   **不要**在这个区域上自己做 `qcom_scm_assign_mem`，否则 `rmtfs_mem` 驱动 probe 会 -22 失败，
   `/dev/qcom_rmtfs_mem1` 消失，rmtfs 起不来。让 `rmtfs_mem` 驱动自己授权。
3. **服务顺序**：模块（qcom_pd_mapper / pdr_interface / qrtr-smd / r11s_sharedmem / rmtfs_mem /
   qcom_q6v5_mss）→ rmtfs + tqftpserv → MSS 启动 → ath10k。
4. **MAC**：7.0.14 的 DT 没有 `local-mac-address`，ath10k 会给随机 MAC。移植脚本用
   `/usr/lib/r11s/wifi-mac` 从 modem DMS 读真实 MAC 并设置（`ec:51:bc:86:26:7d`）。
5. **wlan0 省电**：WCN3990 固件开省电时收不到 auth response，必须 `iw dev wlan0 set power_save off`。


## 3b. 后续发现（2026-04-14 实测）

1. **`qrtr-smd` 必须加载**（前面已写）——这是 modem 能对话的前提。
2. **ath10k 必须在 modem 之前 probe**：ath10k 的 probe 会把 WLAN MSA 区
   （0x85700000，DT `memory-region`）授权给 `{HLOS, MSS_MSA}`；如果 modem 的
   wlan_pd 已经起来占用了该区，ath10k 再授权会报 `-EINVAL (-22)`，随后
   firmware 起不来 / 起来就崩。脚本顺序已改为：模块 → ath10k bind → rmtfs/tqftpserv → MSS。
3. **5GHz 会让 WCN3990 固件崩**：参考 DT 里 wifi 节点有
   `ieee80211-freq-limit = <0x249f00 0x2625a0>`（2400-2500 MHz，即只允许 2.4G）。
   我们暂时用 wpa_supplicant 的 `freq_list=2412 2437 2462 2472` 限制扫描频率；
   彻底方案是把 `ieee80211-freq-limit = <2400000 2500000>` 写进 DTB（需要重打 boot）。
4. **RFSA client 4 (oembackup) 必须动态分配**：厂商 DT 里 `qcom,oembackup_sharedmem@0`
   的 reg 是 `<0 0>`（动态），而 R11T 版驱动硬编码 `0xf6b00000`——该地址在 R11s
   上并没有为 modem 映射，modem 访问会 fault。已改成模块内
   `dma_alloc_coherent(1MB)` + `qcom_scm_assign_mem` 动态分配。
5. **modem 仍会周期性崩溃**（`err_qdi.c:459 EX:wlan_process PC=b00c56a0` 或
   `watchdog SFR Init`），参考系统作者也遇到同类问题；实测崩溃时 wifi 会短暂失效
   后自恢复（remoteproc 自动重启），但连续崩溃多次后 modem 会 offline。
6. **功耗**：modem 崩溃循环功耗极大，PC 的 USB 口供不上电，实测把电池拖空两次。
   测试/使用时请用 5V/2A 以上充电器或带独立供电的 Hub。
   如果暂时不需要 WiFi，可以把 `/etc/default/r11s-wifi` 里的
   `R11S_WIFI_AUTOSTART` 改成 0，开机就不会启动 modem。

## 4. 部署清单（设备上）

```
/usr/lib/firmware/modem/**                      # modem 固件（255 个文件）
/usr/lib/firmware/ath10k/WCN3990/hw1.0/*        # bdwlan_16051.bin / board-2.bin / firmware-5.bin
/usr/lib/firmware/{image,modem_pr,mba.mbn,modem.mdt,wlanmdsp.mbn,modem.b*,adsp.*,cdsp.*,qcom}
/usr/lib/r11s/{rmtfs,tqftpserv,diag-router,wifi-mac,r11s-wifi-up.sh,r11s-wifi-connect,r11s-wifi-status,r11s_sharedmem.ko}
/usr/lib/modules/7.0.14-sdm660+/extra/r11s_sharedmem.ko
/usr/sbin/{iw,wpa_supplicant,wpa_cli,wpa_passphrase,rfkill}
/usr/local/lib/r11s-wpa/{libnl-3,libnl-genl-3,libnl-route-3,libpcsclite}.so.*
/etc/ld.so.conf.d/r11s-wpa.conf
/etc/modules-load.d/r11s-wifi.conf
/etc/systemd/system/{rmtfs,tqftpserv,r11s-wifi,r11s-wifi-powersave,wpa_supplicant}.service
/etc/systemd/network/25-wlan0.network
/etc/wpa_supplicant/wpa_supplicant.conf
/etc/dbus-1/system.d/wpa_supplicant.conf
/usr/share/dbus-1/system-services/fi.w1.wpa_supplicant1.service
```

启用：`rmtfs r11s-wifi r11s-wifi-powersave wpa_supplicant systemd-networkd`（tqftpserv 由脚本拉起）。

## 5. 常用命令

```sh
r11s-wifi-status                 # 查看 wlan0 / wpa / modem 状态
r11s-wifi-connect "SSID" "密码"   # 连接并保存（走 wpa_supplicant + networkd DHCP）
wpa_cli -i wlan0 scan_results     # 扫描
systemctl status r11s-wifi        # 开机自启日志
journalctl -u r11s-wifi -b        # 本次启动的 bring-up 日志
```



## 8. 最终状态（2026-04-14 深夜）与已知限制

### 已经确认可用的部分

- modem 固件 / ath10k 固件 / rmtfs+tqftpserv / r11s-sharedmem / qrtr-smd 全部就位
- **`wlan0` 能正常出现**，能扫描到真实 AP（2.4GHz），MAC 可用真实地址
- 7.2.3 参考内核（`~/下载/boot/r11s-boot-2g.img` 的 kernel+DT + 你的 ext4 ramdisk）
  也能启动你的 rootfs，WiFi 初始化同样正常

### 仍然存在的问题（未解决）

**只要发起关联（association），modem 的 `wlan_process` 就会缺页崩溃：**

```
qcom-q6v5-mss 4080000.remoteproc: fatal error received:
  err_qdi.c:459:EX:wlan_process:1:WLAN RT:107x:PC=b00c56a0
```

- 两版内核（7.0.14 和参考的 7.2.3）**表现完全一致**，所以不是内核版本差异
- 扫描（RX）没问题；一旦关联（TX + 关联流程）就崩，之后 modem 每 ~5.5s 崩一次循环，
  wlan0 失效，直到 modem offline
- 已经排除：qrtr-smd（已加）、MSA 授权顺序（已调）、oembackup 地址（已改动态分配）、
  mdtime（32 字节正常，已内置）、缺失的 `/readwrite/ota_firewall/ruleset`（已补 stub，无效）
- 参考镜像作者自己的记录里也有同一个崩溃（`PC=b00c56a0`，crash #1493+），
  他声称用 mdtime 修好了，但在我们这里 mdtime 一直是正常的，补了也没变化

### 建议的下一步（未执行）

1. **用参考系统自己的 rootfs 验证**：把 `r11s-debian13-rootfs6.sparse.img` 刷到 userdata、
   `r11s-boot-2g.img` 刷到 boot（先备份 46GB 的 userdata），看作者的系统在这台手机上
   WiFi 是否真的能连——能连说明我们的移植还缺东西；不能连说明是这台手机/射频硬件的问题
2. 给 modem 的 `wlan_process` 缺页找线索：需要 modem 侧 ramdump/UART，目前拿不到
3. 如果只是想要「偶尔能上网」，可以不关联，用 `iw` 做监听/扫描类用途

### 日常使用建议

- 默认已设 `R11S_WIFI_AUTOSTART=0`，开机不会启动 modem（省电、稳定）
- 需要 WiFi 时：`/usr/lib/r11s/r11s-wifi-on`（会启动 modem，可能崩溃/耗电）
- 关掉：`/usr/lib/r11s/r11s-wifi-off`


## 9. 2026-04-14 深夜：本轮新发现

1. **rmtfs 的 OPPO 分区别名缺失**：参考脚本里有
   `oem_stanvbk -> oppostanvbk`、`oem_dycnvbk -> oppodycnvbk` 两条链接（modem 用它读
   `/boot/modem_fsg_oem_1/2`、`/oppo/oem_partion`），我们之前没有 → modem 的 EFS/FSG
   请求全部失败。**已补上**（rmtfs 日志现在显示 `open /boot/modem_fsg_oem_1 => 10 (0:0)` 成功）。
2. **参考系统用的是 NetworkManager**（wifi.backend=wpa_supplicant），而且 **NM 依赖 udev**。
   已把参考 rootfs 里的 `udev.deb`、NetworkManager/1.52.1 + nmcli + 缺失的 libnm/libndp/
   libnl/libcurl-gnutls 等 25 个文件装到设备上，wpa_supplicant 改为 D-Bus 模式。
3. **装 udev 的副作用**：udev 会自动按 modalias 加载 `qcom_q6v5_mss`（该驱动的 remoteproc
   默认 auto_boot，会直接把 modem 拉起来）和 `ipa2_lite`（会创建 ipa_lan0/rmnet_ipa0，
   并且和 WiFi 链路冲突）。现在 `R11S_WIFI_AUTOSTART=0` 时脚本会主动
   `echo stop >/sys/class/remoteproc/remoteproc0/state` 并 rmmod 这两个模块，保证开机后
   modem 完全下电、系统稳定（无 failed unit）。
4. **关联时 modem 崩溃仍未解决**：即使补齐 oem 分区、换 NM/udev、改回固件 MAC，
   association 仍然触发 `wlan_process` 缺页（PC=b00c56a0），两版内核一致。


## 10. 用户态已改为 apt 正规安装（离线）

为避免「手拷二进制」的不可维护，参考镜像里 WiFi 相关用户态已全部换成 Debian trixie arm64 的
正式软件包，用离线 dpkg 安装（apt/dpkg 可查询、可升级）：

```
network-manager 1.52.1-1        libnm0 1.52.1-1          wpasupplicant 2:2.10-24
udev 257.13-1~deb13u1          iw 6.9-1+b1              rfkill 2.41.5-0+deb13u1
libnl-3-200 3.7.0-2            libnl-genl-3-200 3.7.0-2  libnl-route-3-200 3.7.0-2
libndp0 1.9-1+b1              libpsl5t64 0.21.2-1.1+b1   libnghttp2-14 1.64.0-1.1+deb13u1
libssh2-1t64 1.11.1-1+deb13u2  librtmp1 2.4+20151223...   libngtcp2-16 1.11.0-1+deb13u1
libngtcp2-crypto-gnutls8 1.11.0-1+deb13u1  libnghttp3-9 1.8.0-1  libcurl3t64-gnutls 8.14.1-2
libpcsclite1 2.3.3-1          libbluetooth3 5.82-1.1    libmm-glib0 1.24.0-1
libteamdctl0 1.31-1+b2
```

`.deb` 包与安装脚本都在工作区：`wifi-port/debs/debs/*.deb` + `wifi-port/deploy-apt.sh`。
（udev 一开始用参考镜像自带的 `udev.deb` 装的，后来又被正式包覆盖，版本一致。）

**注意 NetworkManager 的两个坑**（都已解决，供以后排查参考）：

1. NM 依赖 **udev**：没有 udev 时 wlan0 会被标成 `unmanaged`（"wifi plugin not available"）。
2. NM 的 WiFi/wwan 插件在 `/usr/lib/aarch64-linux-gnu/NetworkManager/<ver>/*.so`，
   **文件属主必须是 root**，否则 NM 会 "skip invalid file ... invalid owner" → 仍不管理 wlan0。


## 11. 最终解决方案（2026-10-25，已实测可用）

### 结论：必须用参考系统的 7.2.3 内核

在**同一台手机**上做了对照实验：

| 内核 | rootfs | 结果 |
|---|---|---|
| 参考 7.2.3（`r11s-boot-2g.img` 的 kernel+DT） | 参考 rootfs | ✅ 连上 yong，IP 192.168.1.100，联网正常 |
| **参考 7.2.3 + 本机 ext4 rootfs（混合 boot）** | 本机 rootfs | ✅ **连上 yong，IP、DNS、apt 全部正常，0 崩溃** |
| 本机 7.0.14 | 本机 rootfs | ❌ 关联时 modem `wlan_process` 缺页（PC=b00c56a0）+ 内核 soft lockup（CPU#3 卡死 1024s） |

**根因**：7.0.14 内核的 ath10k/modem（WLFW）路径有缺陷，作者在 7.2.3 里修了；用户态补不回来。

同时实验确认了两个致命细节：

1. **绝对不能改 wlan0 的 MAC**。参考系统用固件自带的 `dc:55:83:38:1e:19`；在参考系统里把 MAC 改成 modem DMS 的
   `ec:51:bc:86:26:7d` 会**立刻**复现 `err_qdi ... wlan_process PC=b00c56a0` 崩溃。
   （7.0.14 下 ath10k 给的是随机 MAC，7.2.3 下是 permaddr。脚本现在只报告不一致、绝不修改。）
2. **必须启动 `diag-router`**（参考脚本有、我们原来漏了），否则 modem diag 任务饿死。

### 最终镜像

```
wifi-port/hybrid-723-boot.img
  = 参考 7.2.3 kernel + 参考 DT + 本机 ext4 ramdisk
```

刷法（写 boot 分区）：

```sh
adb push hybrid-723-boot.img /tmp/hybrid.img
adb shell 'dd if=/tmp/hybrid.img of=/dev/mmcblk1p21 bs=1M conv=fsync; sync; reboot'
```

### 该内核下需要的东西（都已在设备上）

- `/lib/modules/7.2.3-sdm660-Nan5heng+/`（从参考镜像提取，含 `r11s-sharedmem`、`qcom_pd_mapper`）
- `/etc/modules-load.d/r11s-wifi.conf` = `qcom_pd_mapper` + `r11s-sharedmem`
- WiFi 相关用户态包（network-manager / wpasupplicant / udev / iw / libnl 等，apt 管理）
- `/usr/lib/r11s/`（rmtfs / tqftpserv / diag-router / wifi-mac / 脚本）
- `/etc/default/r11s-wifi` 里 `R11S_WIFI_AUTOSTART=1`（需要开机自动开 WiFi 时）

### 实测结果

- `wlan0:connected`，MAC `dc:55:83:38:1e:19`，SSID `yong` @2437MHz
- DHCP 拿到 `192.168.1.100/24`
- `ping 223.5.5.5` 0% 丢包
- `apt-get update` / `apt-get install` 走 WiFi 正常（已装 `iputils-ping` 验证）
- modem `running`，**0 次 err_qdi / firmware crash / soft lockup**

### 回滚

- 回 7.0.14：`dd if=cur-boot-part.img of=/dev/mmcblk1p21`（WiFi 会再次不可用）
- `/refroot.raw`（2GB，参考 rootfs 镜像）如不需要可删掉腾空间

## 5b. 开关 WiFi（推荐用这个）

```sh
r11s-wifi-on     # 现在开启 + 以后开机自动开启（会启动 modem，耗电）
r11s-wifi-off    # 现在关闭 + 以后开机不自动开启（Modem/ath10k 下电）
r11s-wifi-status # 查看状态
```

开关状态保存在 `/etc/default/r11s-wifi` 的 `R11S_WIFI_AUTOSTART`。

> 注意：本机电池很弱，modem 崩溃循环时功耗极大，PC 的 USB 口供电不够会直接把电池拖空。
> 测试时请用 5V/2A 以上充电器，或者只在需要联网时用 `r11s-wifi-on` 打开。

## 6. 恢复成移植前的状态

```sh
# 停止并禁用移植相关服务
systemctl disable --now r11s-wifi r11s-wifi-powersave wpa_supplicant rmtfs systemd-networkd
rm -f /etc/modules-load.d/r11s-wifi.conf
rm -f /lib/modules/7.0.14-sdm660+/extra/r11s_sharedmem.ko
# 其余文件（固件、二进制、库）留着不影响开机
```

## 7. 产物位置（主机工作区）

```
wifi-port/module/                  # r11s_sharedmem.ko 源码（qcom_r11t_memshare.c 的改造版）+ Makefile
wifi-port/deploy/                  # 所有要部署到设备的文件（脚本/单元/配置）
wifi-port/refroot/@debian/         # 从参考镜像恢复出来的文件（btrfs rootfs）
wifi-port/src/r11s/linux-sdm660-oppor11_s/  # 你的 7.0.14 内核树（从 r11s.tar.gz 备份解出）
wifi-port/cur-boot-part.img        # 移植前设备 boot 分区的完整备份（恢复用）
wifi-port/ref-dtb2.bin / ref.dts   # 参考内核 7.2.3 的 DTB/DTS（对比用）
```

编译模块（需要内核树 + 交叉工具链 + pahole）：

```sh
cd wifi-port/module
export PATH=/home/maoist/r11s/r11s/wifi-port/tools/root/usr/bin:/home/maoist/r11s/toolchain/usr/bin:$PATH
export LD_LIBRARY_PATH=/home/maoist/r11s/toolchain/usr/lib/x86_64-linux-gnu
make -C ../src/r11s/linux-sdm660-oppor11_s ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- M=$PWD modules
```
