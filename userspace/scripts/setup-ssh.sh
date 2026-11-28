#!/bin/bash
#
# 一次性通过 adb 装好 SSH，之后就可以拔掉 USB 走网络。
#
#   ./setup-ssh.sh            # 用 ~/.ssh/id_r11s.pub
#   ./setup-ssh.sh pubkey...  # 自定义公钥
#
set -euo pipefail

PUBS=("$@")
if [ ${#PUBS[@]} -eq 0 ]; then
	PUBS=("$(cat "$HOME/.ssh/id_r11s.pub")")
fi

if ! adb devices | sed -n '2p' | grep -q device; then
	echo "device not on USB; 先把手机插上（第一次只能走 USB）" >&2
	exit 1
fi

echo "==> 安装 openssh-server"
adb shell 'DEBIAN_FRONTEND=noninteractive apt-get install -y openssh-server 2>&1 | tail -3'

echo "==> 写 authorized_keys"
{
	echo 'mkdir -p /root/.ssh && chmod 700 /root/.ssh && rm -f /root/.ssh/authorized_keys.tmp'
	for p in "${PUBS[@]}"; do
		printf "echo '%s' >> /root/.ssh/authorized_keys.tmp\n" "$p"
	done
	echo 'sort -u /root/.ssh/authorized_keys /root/.ssh/authorized_keys.tmp 2>/dev/null > /root/.ssh/authorized_keys || sort -u /root/.ssh/authorized_keys.tmp > /root/.ssh/authorized_keys'
	echo 'rm -f /root/.ssh/authorized_keys.tmp; chmod 600 /root/.ssh/authorized_keys'
} | adb shell sh

echo "==> 配置 sshd"
adb shell 'mkdir -p /etc/ssh/sshd_config.d && cat > /etc/ssh/sshd_config.d/99-r11s.conf <<EOF
PermitRootLogin prohibit-password
UseDNS no
PasswordAuthentication yes
ClientAliveInterval 30
ClientAliveCountMax 6
EOF
systemctl enable ssh >/dev/null 2>&1; systemctl restart ssh; sleep 1; systemctl is-active ssh'

echo "==> 设备侧状态"
adb shell 'ip -4 -brief addr show wlan0; ss -tlnp 2>/dev/null | grep -E ":22\b" || echo "port 22 未监听"'

IP=$(adb shell 'ip -4 -brief addr show wlan0' 2>/dev/null | awk '{print $3}' | cut -d/ -f1)
if [ -n "$IP" ]; then
	echo
	echo "现在可以拔掉 USB 了，测试："
	echo "  ssh -i ~/.ssh/id_r11s root@$IP"
	echo "  ./ssh-phone.sh 'uname -r'"
fi
