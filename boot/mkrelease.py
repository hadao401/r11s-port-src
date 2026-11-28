#!/usr/bin/env python3
"""
把 userdata 备份 tar 流转换成公开发布版 rootfs tar 流。

读取：stdin 的 tar 流（来自 zstd -dc）
写出：stdout 的 tar 流（交给 zstd 压缩）

做的事：
  * 改名：home/maoist -> home/r11s（保留 uid/gid 1000）
  * 用户：passwd/shadow/group/gshadow 里的 maoist -> r11s，密码统一 123456
  * 主机名：maoist -> r11s（hostname/hosts）
  * 剔除全部敏感/个人信息：WiFi 连接（含 PSK）、SSH 主机密钥、我的公钥、
    RDP 私钥与凭据、machine-id、journal、shell 历史、旧 boot 备份、实验镜像
  * 追加：首次启动服务（自动生成 RDP 证书与凭据）、release 标记、motd

不落盘、不需要 root，纯流式。
"""
import io
import re
import sys
import tarfile
import time

PW_HASH = open('/tmp/pw.hash').read().strip()
NOW = int(time.time())

# ---------- 跳过规则（规范化后的路径，不带 ./ 前缀） ----------
SKIP_EXACT = {
    # 个人/设备相关
    'etc/machine-id',
    'var/lib/dbus/machine-id',

    'etc/gdm3/daemon.conf.bak',
    # 我的 SSH 公钥
    # SSH 主机密钥（发布包里不能带，首次启动 sshd 会重新生成）
    'etc/ssh/ssh_host_rsa_key', 'etc/ssh/ssh_host_rsa_key.pub',
    'etc/ssh/ssh_host_ecdsa_key', 'etc/ssh/ssh_host_ecdsa_key.pub',
    'etc/ssh/ssh_host_ed25519_key', 'etc/ssh/ssh_host_ed25519_key.pub',
    'etc/ssh/ssh_host_dsa_key', 'etc/ssh/ssh_host_dsa_key.pub',
    # RDP 私钥与凭据（首次启动重新生成）
    'etc/gnome-remote-desktop/tls.key', 'etc/gnome-remote-desktop/tls.crt',
    'etc/gnome-remote-desktop/tls-user.key', 'etc/gnome-remote-desktop/tls-user.crt',
    # 体积大 / 与发布无关的残留
    'twrp.img', 'idle-test-boot.img', 'selfbuilt-723-boot-wdtfix.img',
    'debian.tar.gz',
    # shell 历史
    'root/.bash_history', 'root/.selected_editor', 'root/.viminfo',
    # 内核模块目录里的 build/source 符号链接指向作者的源码树路径，发布包里是悬空的
    'usr/lib/modules/7.2.3-sdm660-Nan5heng/build',
    'usr/lib/modules/7.2.3-sdm660-Nan5heng/source',
    'usr/lib/modules/7.0.14-sdm660+/build',
    'usr/lib/modules/7.0.14-sdm660+/source',
    'usr/lib/modules/7.2.3-sdm660-Nan5heng+/build',
    'usr/lib/modules/7.2.3-sdm660-Nan5heng+/source',
    'root/.wget-hsts', 'root/.cache',
    'home/maoist/.bash_history',
    'home/maoist/.local/share/recently-used.xbel',
}

SKIP_PREFIX = (
    # 目录类（含其下所有内容）
    'etc/NetworkManager/system-connections',
    'root/.ssh',
    'root/boot-backup',
    'var/lib/gnome-remote-desktop',
    'home/maoist/.cache',
    'home/maoist/.ssh',
    'home/maoist/.local/share/Trash',
    'var/log/journal',
    'var/lib/gdm3/.cache',
    'var/lib/AccountsService/users',
)

# 需要改写内容的文件
REWRITE = {'etc/passwd', 'etc/shadow', 'etc/group', 'etc/gshadow',
           'etc/hostname', 'etc/hosts'}

RENAME = [('home/maoist', 'home/r11s')]


def norm(name: str) -> str:
    n = name
    while n.startswith('./'):
        n = n[2:]
    return n.rstrip('/') if n not in ('.', '') else ''


def skip(n: str) -> bool:
    if n in SKIP_EXACT:
        return True
    for p in SKIP_PREFIX:
        if n == p or n.startswith(p + '/'):
            return True
    return False


def rename(n: str) -> str:
    for a, b in RENAME:
        if n == a:
            return b
        if n.startswith(a + '/'):
            return b + n[len(a):]
    return n


def rewrite(n: str, data: bytes) -> bytes:
    t = data.decode('utf-8', 'replace')
    if n in ('etc/passwd', 'etc/group', 'etc/gshadow'):
        t = t.replace('maoist', 'r11s')
    elif n == 'etc/shadow':
        out = []
        for line in t.splitlines(True):
            name = line.split(':', 1)[0]
            if name in ('root', 'maoist'):
                new = name if name == 'root' else 'r11s'
                rest = line.split(':', 7)
                rest[0] = new
                rest[1] = PW_HASH
                out.append(':'.join(rest[:8]).rstrip('\n') + '\n')
            else:
                out.append(line)
        t = ''.join(out)
    elif n == 'etc/hostname':
        t = 'r11s\n'
    elif n == 'etc/hosts':
        t = re.sub(r'\bmaoist\b', 'r11s', t)
    return t.encode()


# ---------- 追加的新文件 ----------
NEW_FILES = [
    ('etc/r11s-release', 0o644, f"""R11S-DEBIAN-RELEASE
build       : 2026-11-01
distro      : Debian 13 (trixie) arm64
kernel      : 7.2.3-sdm660-Nan5heng (self-built)
user        : r11s / 123456   (sudo 可用)
root        : root / 123456
ssh         : ssh r11s@<本机 IP>
rdp         : <本机 IP>:3389  (r11s / 123456)
notes       : GPU 固件已移除（freedreno 在本机会 hang）；
              sleep/suspend target 已 mask（否则 GNOME 空闲 900s 挂起后无法唤醒）
""" ),
    ('usr/local/sbin/r11s-firstboot.sh', 0o755, """#!/bin/sh
# R11S 首次启动配置：生成 RDP 证书、设置凭据、启用相关服务
set -u
D=/etc/gnome-remote-desktop
mkdir -p "$D" /var/lib/gnome-remote-desktop/.local/share/gnome-remote-desktop
if [ ! -f "$D/tls.key" ]; then
	openssl req -new -x509 -nodes -newkey rsa:2048 \\
		-keyout "$D/tls.key" -out "$D/tls.crt" \\
		-days 3650 -subj "/CN=r11s" >/dev/null 2>&1
fi
cp -f "$D/tls.crt" "$D/tls-user.crt" 2>/dev/null
cp -f "$D/tls.key" "$D/tls-user.key" 2>/dev/null
chown root:gnome-remote-desktop "$D/tls.key" "$D/tls.crt" 2>/dev/null
chmod 640 "$D/tls.key"; chmod 644 "$D/tls.crt"
chown r11s:r11s "$D/tls-user.key" "$D/tls-user.crt" 2>/dev/null
chmod 600 "$D/tls-user.key"
chown -R gnome-remote-desktop:gnome-remote-desktop /var/lib/gnome-remote-desktop
grdctl --system rdp set-tls-cert "$D/tls.crt" >/dev/null 2>&1
grdctl --system rdp set-tls-key  "$D/tls.key" >/dev/null 2>&1
grdctl --system rdp set-credentials r11s 123456 >/dev/null 2>&1
grdctl --system rdp enable >/dev/null 2>&1
systemctl enable gnome-remote-desktop.service >/dev/null 2>&1
systemctl restart gnome-remote-desktop.service >/dev/null 2>&1
su - r11s -c 'XDG_RUNTIME_DIR=/run/user/1000 systemctl --user enable gnome-remote-desktop' >/dev/null 2>&1
touch /var/lib/r11s-firstboot.done
exit 0
"""),
    ('etc/systemd/system/r11s-firstboot.service', 0o644, """[Unit]
Description=R11S first boot setup (RDP TLS + credentials)
After=network.target
ConditionPathExists=!/var/lib/r11s-firstboot.done

[Service]
Type=oneshot
ExecStart=/usr/local/sbin/r11s-firstboot.sh
RemainAfterExit=yes

[Install]
WantedBy=multi-user.target
"""),
    ('etc/motd', 0o644, """
OPPO R11s — Debian 13 (trixie) arm64

  用户 / 密码 : r11s / 123456      (sudo 可用)
  root        : root / 123456
  远程桌面    : <本机IP>:3389      (r11s / 123456)
  SSH         : ssh r11s@<本机IP>

改密码: passwd r11s / passwd root
远程桌面凭据: grdctl --system rdp set-credentials r11s <新密码>

"""),
]

NEW_LINKS = [
    ('etc/systemd/system/multi-user.target.wants/r11s-firstboot.service',
     '/etc/systemd/system/r11s-firstboot.service'),
]


def main():
    inp = tarfile.open(fileobj=sys.stdin.buffer, mode='r|')
    out = tarfile.open(fileobj=sys.stdout.buffer, mode='w|', format=tarfile.PAX_FORMAT,
                       bufsize=1 << 20)
    for m in inp:
        n = norm(m.name)
        if not n:
            continue
        if skip(n):
            continue
        newn = rename(n)
        data = None
        if m.isreg():
            fobj = inp.extractfile(m)
            data = fobj.read() if fobj is not None else b''
            if n in REWRITE:
                data = rewrite(n, data)
        ti = tarfile.TarInfo(newn)
        ti.mode = m.mode
        ti.uid = m.uid
        ti.gid = m.gid
        ti.mtime = m.mtime
        ti.type = m.type
        # 只保留 xattr 之类，丢掉会覆盖路径/大小的 PAX 记录
        ti.pax_headers = {k: v for k, v in (m.pax_headers or {}).items()
                          if k not in ('path', 'linkpath', 'size', 'SCHILY.dev',
                                       'SCHILY.ino', 'SCHILY.nlink')}
        if m.isreg():
            ti.size = len(data)
            out.addfile(ti, io.BytesIO(data))
        elif m.issym():
            ti.linkname = rename(norm(m.linkname)) if not m.linkname.startswith('/') else m.linkname
            out.addfile(ti)
        elif m.islnk():
            ti.linkname = rename(norm(m.linkname))
            out.addfile(ti)
        else:
            ti.size = 0
            out.addfile(ti)

    for path, mode, text in NEW_FILES:
        b = text.encode()
        ti = tarfile.TarInfo(path)
        ti.mode = mode
        ti.uid = ti.gid = 0
        ti.mtime = NOW
        ti.size = len(b)
        out.addfile(ti, io.BytesIO(b))

    for path, target in NEW_LINKS:
        ti = tarfile.TarInfo(path)
        ti.type = tarfile.SYMTYPE
        ti.linkname = target
        ti.mode = 0o777
        ti.uid = ti.gid = 0
        ti.mtime = NOW
        out.addfile(ti)

    out.close()


if __name__ == '__main__':
    main()
