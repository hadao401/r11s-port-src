# userdata 备份

## 当前备份

| 项 | 值 |
|---|---|
| 文件 | `wifi-port/backup/userdata-1101-2319.tar.zst` |
| 大小 | 5,256,202,179 字节（4.9 GB） |
| md5 | `2fddf0c70df98be9d5a34b97972b7509` |
| 归档格式 | tar（含 xattrs / acls，保留数字属主）→ zstd -3 压缩 |
| 解压后 | 8,749,793,280 字节（8.1 GB），141,225 个条目 |
| 创建时间 | 2026-11-01 23:12–23:21 |
| 对应系统状态 | 内核 `7.2.3-sdm660-Nan5heng`（自编译，含电量计/看门狗/GPU DTB 修复）<br>WiFi + SSH + 远程桌面可用，GPU 固件已移除 |

### 备份里包含什么

整个 `/` 文件系统（userdata 分区 `mmcblk1p69`）的内容，**排除**：

- `/proc` `/sys` `/dev` `/run` `/tmp` `/lost+found`（虚拟或临时）
- `/var/cache`（919 MB 可重建缓存）
- `/var/lib/apt/lists`（105 MB，`apt update` 重建）
- `/home/maoist/.cache`（64 MB）

tar 只跳过了几个 socket 文件（`/var/lib/gdm3/.cache/ibus/dbus-*`），无影响。

## 为什么是 tar 而不是分区镜像

分区 46 GB，实际只用了 6.9 GB。裸镜像要传 46 GB（WiFi 实测下行 <125 KB/s，USB 也要 20 分钟），
而 tar 只有 4.9 GB 且能单独提取某个文件。

## 校验

```sh
# 完整性
zstd -t backup/userdata-1101-2319.tar.zst

# 内容抽查
zstd -dc backup/userdata-1101-2319.tar.zst | tar -t | head -20

# 与设备上重新打包的结果比对（如重新备份）
md5sum backup/userdata-1101-2319.tar.zst
```

## 恢复方式

### A. 只取某个文件（最常见）

```sh
cd /tmp && mkdir -p restore && cd restore
zstd -dc /path/to/userdata-1101-2319.tar.zst | tar -x ./etc/systemd/logind.conf.d/99-r11s.conf ./usr/lib/r11s/
```

### B. 在正在运行的系统上覆盖恢复（谨慎）

```sh
# 推回手机
adb push backup/userdata-1101-2319.tar.zst /tmp/
adb shell 'cd / && zstd -dc /tmp/userdata-1101-2319.tar.zst | tar -xpf - --numeric-owner --xattrs --acls'
adb shell 'sync; reboot'
```

> 覆盖 `/usr` `/lib` 时如果系统正在运行，部分文件（正在被执行的二进制）可能恢复失败，
> 建议在 TWRP 里做，或者只恢复出问题的目录。

### C. 整机重刷（最彻底）

1. 进 TWRP（刷 `recovery.img` 到 boot 分区）
2. 格式化 userdata 为 ext4
3. `adb push` 备份到 /tmp，挂载 userdata 到 /data，解压进去
4. 刷回正常的 boot 镜像（`/root/boot-backup/` 里有备份）

## 需要的配套文件（不在 userdata 里）

| 内容 | 位置 |
|---|---|
| boot 分区镜像（4 个，含出厂 7.0.14） | 手机 `/root/boot-backup/`（本备份内也有） |
| GPU 固件（已禁用） | `wifi-port/gpu-firmware/gpu-fw.tar.gz` |
| 内核源码树 | `r11s/k72/R11S-7.2.3-sdm660-Nan5heng/` |
| 内核构建产物 | `wifi-port/selfbuilt-723-*.img`、`k72-modules/` |
| 参考系统镜像 | `r11s/r11s-debian13-rootfs6.sparse.img` |

## 备份 1110（2026-11-10 03:55，当前已知良好状态）

| 项 | 值 |
|---|---|
| 文件 | `wifi-port/backup/userdata-1110-0355.tar.zst` |
| 大小 | 3,241,171,289 字节（3.0 GB，解压后 8,217,374,720 ≈ 7.7 GB）|
| md5 | `092df12ed5127b39fa6c176543416933`（手机/宿主机两侧一致，zstd -t 通过）|
| 对应系统状态 | 内核 `selfbuilt-723-a5xxfix`（5 个 a5xx 补丁 + XR30）+ 软件渲染档（llvmpipe/cairo）+ Wayland 会话正常 + WiFi 192.168.3.208 + 壁纸正常无伪影。autologin=关闭，Adreno 固件在 gpu-fault-guard 保险丝目录，`/usr/bin/gnome-shell` 为直通包装壳（无注入）|
| 与 1101 备份的差异 | KDE 卸载（-2.7GB）、mesa 实验产物清理、§20 实验配置已回滚 |
| 恢复方式 | 同上文 A/B/C |
| 配套内核 | `wifi-port/selfbuilt-723-a5xxfix-boot.img`（md5 `5b4a511c2a529236235a817042759df3`，本备份状态对应内核）|

> 注意：内核已试过 XR24 版（`selfbuilt-723-xr24nofence-boot.img`，无害可换）；
> `selfbuilt-723-fencefix-boot.img` 有提交节流副作用，勿用（见 §20.6）。

## 2026-11-10 整机备份（GPU 渲染修复完成态）

位置：`/home/maoist/r11s/backups/2026-11-10-gpu-fix/`（约 8.8 GB）

| 内容 | 大小 | 说明 |
|---|---|---|
| `full/rootfs-2026-11-10.tar.gz` | 7.87 GB | Debian 根文件系统（p69，8.9 GB 已用）完整 tar；md5 `3e14b583af36083e12396db09b004b57`，`gzip -t` 通过 |
| `partitions/*.img.zst` | 1.5 GB | 除 userdata/system 外全部 67 个分区（含 vendor 1.3G、modem 51M、boot/bootbak/xbl/tz/…）+ `mmcblk1.partitions.txt` |
| `snapshot-project.tar.gz` | 36 MB | 项目文件：文档、mutter 补丁、deb 包及打包源码、deploy、tools、两版内核镜像 |
| `kernel-changes/` | 188 KB | DTS、dpu_kms.c、dpu_encoder.c、dpu_encoder_phys_cmd.c 原件 + mutter 补丁 |
| `device/` | 1.4 MB | environment、monitors.xml、AccountService、systemd 单元、dpkg 列表、divert 列表、dmesg、journal |
| `RESTORE.md` / `RESTORE-FULL.md` / `MANIFEST.txt` | — | 恢复步骤与校验清单 |

- 设备侧也保留了一份 `/home/maoist/rootfs-backup-2026-11-10.tar.gz`（7.9 GB，剩余 29 GB）
- 未备份：`mmcblk1p66`（Android system，用户确认不需要）
- 宿主机剩余空间约 8.2 GB（备份前约 17 GB）
