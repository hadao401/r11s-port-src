# 用 SSH 代替 adb 操作手机（不占 USB）

手机现在可以插着充电器随便放，**所有操作走 WiFi + SSH**。USB 只在「首次装机 / 网络挂了 / 刷坏了」的时候才需要。

## 1. 手机侧现状（已配好）

| 项 | 值 |
|---|---|
| sshd | `openssh-server`，`systemctl is-enabled ssh` = enabled |
| 监听 | `0.0.0.0:22`（`ssh.socket` 激活） |
| root 登录 | 仅公钥：`PermitRootLogin prohibit-password` |
| 授权公钥 | `~/.ssh/id_r11s.pub`（宿主机）→ `/root/.ssh/authorized_keys` |
| 主机名 | `maoist`（和宿主机用户同名，容易看混） |
| IP | `192.168.3.155/24`（DHCP） |
| wlan0 MAC | `dc:55:83:38:1e:19`（**由 serialno 派生，固定不变**） |
| 时间 | RTC 坏（`1970-01-01`），靠 `systemd-timesyncd` 联网后同步 |

## 2. 宿主机侧工具

```sh
cd /home/maoist/r11s/r11s/wifi-port
./ssh-phone.sh                 # 交互 shell
./ssh-phone.sh 'uname -r'      # 跑命令
```

`ssh-phone.sh` 找 IP 的顺序：**缓存 `/tmp/r11s-phone-ip` → ARP 表按 MAC 前缀 `dc:55:83` → 广播 ping 扫 `192.168.3.0/24`**，
所以 DHCP 换地址也不影响。想换网段就 `R11S_SUBNET=192.168.x ./ssh-phone.sh`。

直连也行：

```sh
ssh -i ~/.ssh/id_r11s root@192.168.3.155
```

> 第一次连会提示 host key；如果之前那个地址上跑过别的系统（参考系统的 sshd），要
> `ssh-keygen -f ~/.ssh/known_hosts -R 192.168.3.155` 清掉旧 key，否则报
> `Host key verification failed`。

## 3. 首次安装（已做过，留档）

只能走 USB 一次（屏幕不亮，没有别的入口）：

```sh
adb shell "date -u -s '$(date -u +'%Y-%m-%d %H:%M:%S')'"   # RTC 坏，先对时，否则 apt 报 not live until
./setup-ssh.sh                                             # 装 openssh-server + 公钥 + sshd 配置
```

装完 sshd 端口起来后即可拔 USB。

## 4. 手机上留的备份（远程回滚，不需要 USB）

`/root/boot-backup/`（md5 已核对）：

| 文件 | md5 | 说明 |
|---|---|---|
| `selfbuilt-723-boot.img` | `95038215c01fefd6b354f9f9d2bc58bb` | 当前在跑的（自编译 7.2.3） |
| `hybrid-723-boot.img` | `23619b4c07815c239aabb94bf45aee01` | 作者原版 7.2.3 + 本机 ramdisk |
| `cur-boot-part.img` | `b533e1a7686944c7348ce32eecdda67b` | 最初的 7.0.14 boot 分区（最终回滚） |

远程刷内核（**注意**：刷坏了就连不上，只能再插 USB）：

```sh
./ssh-phone.sh 'dd if=/root/boot-backup/hybrid-723-boot.img of=/dev/mmcblk1p21 bs=1M conv=fsync; sync; reboot'
```

## 5. 注意事项

- **RTC 坏**：每次重启后时间回到 `1970-01-01`，`timesyncd` 要等 WiFi 起来才会同步；
  刚开机就 `apt-get` 可能报 `Repository ... not live until ...`，等几秒或手动
  `ssh-phone.sh "date -u -s '$(date -u +'%Y-%m-%d %H:%M:%S')'"`。
- **供电**：跑 WiFi+modem 约 600 mA，USB SDP 口只有 500 mA（会净放电，实测 15 分钟掉电关机）。
  必须用 5 V/2 A 充电头；`usb_type` 应该显示 `DCP` 而不是 `SDP`。
- **WiFi 崩溃（已知未解）**：modem 侧 WLFW 偶发 `err_qdi ... wlan_process PC=b00c56a0`，
  崩了之后 ath10k recovery 救不回来，只能重启；重启后约 8 s WiFi 自动回来。
- 刷机/重启前仍按约定先说一声。
