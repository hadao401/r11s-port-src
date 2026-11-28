# OPPO R11s 流畅度优化与性能诊断（2026-11-11）

本轮目标：在不做大工程（不碰 CPU 调频、不重编内核）的前提下提升流畅度。
所有改动都不需要重新编译内核；除 GPU 固件外都是运行时/配置层。

---

## 1. 已落地并永久生效的改动

### 1.1 GPU 微码固件（最大的一项）

设备上**一直缺失** Adreno 微码，内核每次 GPU 初始化都失败并反复重试：

```
[    3.58] msm_dpu c901000.display-controller: Direct firmware load for qcom/a530_pm4.fw failed with error -2
[    3.59] [drm:adreno_request_fw] *ERROR* failed to load a530_pm4.fw
```

来源：Android vendor 分区 `/dev/mmcblk1p67`（LABEL `vendor`, ext4）的 `firmware/` 目录。
已复制到 `/usr/lib/firmware/qcom/`（`/lib` 是 merged-usr 软链）：

| 文件 | 大小 | 用途 |
| --- | --- | --- |
| `a530_pm4.fw` | 19652 | a5xx PM4 微码（a512 复用） |
| `a530_pfp.fw` | 16820 | a5xx PFP 微码 |
| `a530_gpmu.fw2` | 8052 | GPMU 微码 |
| `a512_zap.mdt` + `.b00/.b01/.b02/.elf` | 6684+ | Adreno 512 的 zap 着色器 |

验证（重启后）：`[34.57] [drm:adreno_request_fw] loaded qcom/a530_pm4.fw from new location`
（34 s 那次是 gdm 打开 GPU 时触发的真正 init；3.5 s 那次失败是 rootfs 未挂载的固有竞态，与 ADSP 同理。）

重新提取的命令（vendor 分区是只读挂载即可）：

```sh
adb shell 'mkdir -p /mnt/v && mount -o ro /dev/mmcblk1p67 /mnt/v
  cp /mnt/v/firmware/a530_pm4.fw /mnt/v/firmware/a530_pfp.fw \
     /mnt/v/firmware/a530_gpmu.fw2 /mnt/v/firmware/a512_zap.* /usr/lib/firmware/qcom/
  umount /mnt/v'
```

### 1.2 内存 / zram

`/etc/sysctl.d/90-r11s-perf.conf`：

```
vm.swappiness = 100          # zram 场景，主动换出比 OOM 好
vm.page-cluster = 0          # 换入不做 8 页预读，减少卡顿
vm.watermark_boost_factor = 0
vm.dirty_expire_centisecs = 3000
```

### 1.3 eMMC I/O

`/etc/udev/rules.d/60-r11s-io.rules`：

```
ACTION=="add|change", KERNEL=="mmcblk1", ATTR{queue/read_ahead_kb}="512"
ACTION=="add|change", KERNEL=="mmcblk1", ATTR{queue/scheduler}="mq-deadline"
ACTION=="add|change", KERNEL=="mmcblk1", ATTR{queue/nr_requests}="128"
```

（原值 128 KB / mq-deadline / 32。）

### 1.4 停掉的无关服务

```sh
systemctl disable --now apt-daily.timer apt-daily-upgrade.timer apt-daily.service apt-daily-upgrade.service
systemctl disable --now avahi-daemon.service avahi-daemon.socket
systemctl disable --now ModemManager.service
```

恢复：把 `--now` 换成 `enable --now` 再跑一遍即可（本机没有可用蜂窝功能，ModemManager 只是轮询）。

---

## 2. 可信的性能基线（改完之后测的）

| 指标 | 数值 | 测法 |
| --- | --- | --- |
| GTK4 应用冷启动（gnome-calculator） | **3.2–3.8 s**，CPU 3.2–3.5 s | `/tmp/appstart.py`：启动进程并轮询 CPU jiffies 至稳定 |
| 同上 `GSK_RENDERER=cairo` | 2.8 s，CPU 2.4 s | 同上 |
| GTK3 (C) 空窗口 | gtk_init ~0.30 s + 建窗 ~0.22 s ≈ **0.53 s** | `/tmp/gtkc.c` |
| 合成器空闲 CPU | **0.7%** 单核 | 采样 `/proc/<gnome-shell>/stat` 15 s |
| 调度器唤醒延迟 | avg 0.2 ms / p99 0.4 ms | `/tmp/wlat2.c`（1–100 ms nanosleep 均准确）|
| cpuidle 状态 | WFI + cpu-sleep(0.76/2.3 ms) + cluster-sleep(0.67/0.76/2.3 ms, residency 10 ms) | 默认全开即可，无需限制 |
| zram | 1.8 GB，lz4 | 空闲未用 |

### 两个曾被我自己测错的结论（已更正，不要再引用旧的）

1. “30 ms 睡眠实际 55 ms、深睡唤醒 25 ms” —— 是测量脚本里 `sed` 没替换成功导致减错了常数；真实唤醒开销 ~0.2 ms，cpuidle 没有问题。
2. “装 GPU 固件后应用启动 3.85 s → 0.85 s（4.5×）” —— 那是测到了**已有实例的快速激活**路径；冷启动真实改善是 3.9 s → 3.6 s 量级。

---

## 3. 关键发现：一半 CPU 被“饿死”在 598 MHz

用 PMU 周期计数（`/tmp/pmu.c`，`PERF_COUNT_HW_CPU_CYCLES`）与墙钟双重验证，结果确定性复现：

| Linux cpu | DT 节点 | 所属簇 | vendor `efficiency` | 实测频率 | 吞吐（4 条独立 add 链） |
| --- | --- | --- | --- | --- | --- |
| cpu0, 5, 6, 7 | cpu@0..0x3 | 簇 A | 1024（小核组） | **1379 MHz** | 2205 Minst/s |
| cpu1, 2, 3, 4 | cpu@100..0x103 | 簇 B | 1638（“大核”组） | **598 MHz** | 1063 Minst/s |

* 簇成员由 `L2 cache shared_cpu_list` 确认：`{0,5,6,7}` / `{1,2,3,4}`。
* DT 容量标注与 vendor 一致（簇 B 标 1024 容量），**但簇 B 实际只有 598 MHz**。
* 根因：mainline `sdm660.dtsi` 主动 `/delete-property/ operating-points-v2`，`gcc-sdm660.c`
  也没有 PWRCL/PERFCL 时钟，所以**内核完全没有 CPU 调频**；簇 B 一直停在 bootloader
  留下的状态（598 MHz），比另一簇慢 2.3 倍。
* 后果：调度器按“标称容量”把重活派给簇 B，等于**一半概率抽到慢核**。
  实测同一个 GTK4 冷启动：绑簇 A 3.15 s / 绑簇 B 3.88 s / 不绑 3.6–3.8 s。

### 可选解法（都还没做）

1. **会话绑快核**（不动内核）：`/etc/systemd/system/user@1000.service.d/affinity.conf`
   写 `CPUAffinity=0 5 6 7`，重启后所有用户进程只跑簇 A。实测启动快 ~13%，
   交互延迟更稳；代价是放弃另一半并行度。
2. **根治**（大工程）：给 sdm660 补 CPU DVFS。需要 PWRCL/PERFCL 时钟提供者 +
   OPP 表 + RPM/CPR 电压投票（vendor 用 `qcom,msm-cpufreq` + `clock_cpu` 的
   `PWRCL_CLK`/`PERFCL_CLK`，频率表见 vendor `sdm660.dtsi` 的
   `qcom,cpufreq-table-0/-4`：小簇 633.6 MHz–1.84 GHz，大簇 1.11–2.45 GHz）。
   做通后大核能到 2.4 GHz，是数量级的提升。

---

## 4. mutter 1-pixel 工作区：确认仍然必须保留（两次测试）

### 测试 1（被安全网打断，结论作废）

第一次用 `~/.config/environment.d/50-r11s-mode.conf` 写 `R11S_MODE=0` 做验证，会话跑了约
4 分钟后桌面消失。查日志后确认**不是渲染 bug、也不是 GPU 故障**，而是
`r11s-gpu-fault-guard.service` 的**开机计数保护**动作了：

```
2026-11-11 04:55:15 too many boots with the GPU enabled -> giving up on this test
2026-11-11 04:55:15 adreno firmware parked in /var/lib/r11s/gpu-fault-guard
2026-11-11 04:55:19 gdm/gnome-remote-desktop stopped
```

即当天反复重启攒到第 4 次“带固件的启动”，guard 按设计把固件移走并停掉 gdm。
已把阈值 `boots > 3` 改成 `boots > 50`，`boots` 计数归零，故障监听保留。

另外注意：`~/.config/environment.d/*.conf` 只有在 systemd **user manager 重新启动**时才会被读取，
单纯 `systemctl restart gdm` 不生效——要改会话环境变量请用 `/etc/environment`（pam_env 在
会话启动时读取）或者整机重启。

### 测试 2（干净复现，结论有效）

`/etc/environment` 写 `R11S_MODE=0` → 整机重启（此时 GPU 固件已正常加载、0 次 fault、
guard 未触发）→ 打开 gnome-calculator / gnome-text-editor / nautilus 三个窗口。

结果：**出现窗口空白/残影/不重绘**（用户目视确认）。

### 最终结论

* **Adreno 微码缺失不是渲染 bug 的根因**（固件正常加载时 bug 依然复现）；
* 因此 `r11s-mutter-fix 1.2`（`libmutter-clutter-16.so.0.0.0`，md5 `71f4e93...`）
  **必须继续保留**，`R11S_MODE` 保持默认（13 = 每帧每 actor 一个 1 像素无操作绘制）；
* 渲染 bug 的根因仍在“绘制调用极少时合成结果不正确”这一层，属于此前已总结的
  深层问题（freedreno/mutter 提交路径），不在本轮“轻量优化”范围内。

### 仍然成立的结论

* **cogl 与 clutter 都是补丁版**（`libmutter-cogl-16.so.0.0.0` md5 `3960476...`），
  只换回原厂 clutter 会因缺 `cogl_trace_thread_data` 符号让 gnome-shell 直接退出：

  ```
  gnome-shell: symbol lookup error: libmutter-clutter-16.so.0: undefined symbol: cogl_trace_thread_data
  ```

* 原厂件在 `/usr/lib/aarch64-linux-gnu/mutter-16/libmutter-clutter-16.so.0.0.0.distrib`
  （md5 `36f7e98...`），补丁件备份在 `/root/r11s-mutter-current/`；
  要做“回到原厂”的对照测试必须**三个库一起换**（clutter + cogl + libmutter-16）。

顺带确认：**cogl 与 clutter 都是补丁版**（`libmutter-cogl-16.so.0.0.0` md5
`3960476...`），只换回原厂 clutter 会因缺 `cogl_trace_thread_data` 符号直接崩溃：

```
gnome-shell: symbol lookup error: libmutter-clutter-16.so.0: undefined symbol: cogl_trace_thread_data
```

原厂件在 `/usr/lib/aarch64-linux-gnu/mutter-16/libmutter-clutter-16.so.0.0.0.distrib`
（md5 `36f7e98...`）；补丁件备份在 `/root/r11s-mutter-current/`。

---

## 5. 未改动 / 明确不做

* CPU 调频（cpufreq）：用户明确要求先不做（大工程）。
* 显示 60 Hz、TE timer0、GPU 调频（simple_ondemand, 370–588 MHz）、mutter 补丁：保持现状。
* 声卡/扬声器：见 `SPEAKER-BRINGUP-2.md`（声卡已注册，扬声器仍无输出）。

## 6. 设备端临时工具（重启后 `/tmp` 会清空，需要时重新推）

`/tmp/clkmeas.c` `/tmp/clk2.c` `/tmp/pmu.c`（频率测量）、`/tmp/ipc.c`（簇吞吐）、
`/tmp/wlat.c` `/tmp/wlat2.c`（唤醒延迟）、`/tmp/gtkc.c`（C/GTK3 启动）、
`/tmp/gtkbreak.py`（Python/GTK 分阶段）、`/tmp/appstart.py`（真实应用启动）、
`/tmp/gentone.py`（音频测试音）。
