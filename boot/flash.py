#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""
OPPO R11s (SDM660) Debian rootfs 刷写工具 —— ext4 镜像直刷版

流程：
  1. fastboot 刷 TWRP 到 boot 分区并启动
  2. 在 TWRP 里把 rootfs 镜像.gz 流式解压直写 userdata 分区（不暂存、不解压几万个文件）
  3. 写回真正的 boot.img
  4. 重启

用法：
  python flash.py                # 正常刷写（会二次确认）
  python flash.py --verify       # 刷写前校验 SHA256
  python flash.py --yes          # 跳过确认
  python flash.py --list         # 只列出当前 adb / fastboot 设备
  python flash.py --rootfs X     # 指定 rootfs 镜像

手机需先进入 fastboot：关机 → 按住「音量下 + 电源」→ 插 USB。
"""

import argparse
import hashlib
import os
import shutil
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
BOOT = os.path.join(HERE, "boot.img")
TWRP = os.path.join(HERE, "twrp-recovery.img")
ROOTFS = os.path.join(HERE, "r11s-rootfs-1128.img.gz")
BYNAME = "/dev/block/bootdevice/by-name"

ADB = None
FASTBOOT = None


def say(msg):
    print("  " + msg, flush=True)


def die(msg, code=1):
    print("\n✗ " + msg, file=sys.stderr, flush=True)
    sys.exit(code)


def human(n):
    for u in ("B", "KB", "MB", "GB"):
        if n < 1024 or u == "GB":
            return "%.1f %s" % (n, u)
        n /= 1024.0


def find_tool(name):
    local = os.path.join(HERE, name)
    if os.name == "nt":
        local += ".exe"
    if os.path.isfile(local):
        return local
    return shutil.which(name)


def run(cmd, check=True, quiet=False, **kw):
    if not quiet:
        say("$ " + " ".join(cmd))
    p = subprocess.run(cmd, capture_output=True, text=True, **kw)
    if check and p.returncode != 0:
        die("命令失败：%s\n%s%s" % (" ".join(cmd), p.stdout, p.stderr))
    return p


def adb(*args, **kw):
    return run([ADB] + list(args), **kw)


def adb_state():
    p = subprocess.run([ADB, "get-state"], capture_output=True, text=True)
    return (p.stdout or "").strip() if p.returncode == 0 else None


def wait_adb(timeout=180):
    say("等待 adb 设备（recovery）…")
    t0 = time.time()
    while time.time() - t0 < timeout:
        st = adb_state()
        if st in ("device", "recovery"):
            say("adb 已连接：" + st)
            return st
        time.sleep(2)
    die("等待 adb 超时")


def wait_fastboot(timeout=180):
    say("等待 fastboot 设备…")
    t0 = time.time()
    while time.time() - t0 < timeout:
        p = subprocess.run([FASTBOOT, "devices"], capture_output=True, text=True)
        if (p.stdout or "").strip():
            say("fastboot 已连接")
            return True
        time.sleep(2)
    die("等待 fastboot 超时（请关机后按住 音量下+电源 再插 USB）")


def sha256_of(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(4 * 1024 * 1024), b""):
            h.update(chunk)
    return h.hexdigest()


def verify_files(files):
    sums = os.path.join(HERE, "SHA256SUMS")
    if not os.path.isfile(sums):
        say("没有 SHA256SUMS，跳过校验")
        return
    want = {}
    with open(sums, encoding="utf-8") as f:
        for line in f:
            parts = line.split()
            if len(parts) == 2:
                want[parts[1]] = parts[0]
    for path in files:
        name = os.path.basename(path)
        if name not in want:
            continue
        say("校验 %s …" % name)
        got = sha256_of(path)
        if got != want[name]:
            die("SHA256 不匹配：%s\n  期望 %s\n  实际 %s" % (name, want[name], got))
        say("  %s OK" % name)


def stream_rootfs(rootfs):
    """把 .gz 通过 adb shell 流式解压直写 userdata，不暂存到手机"""
    cmd = [ADB, "shell",
           "gzip -dc | dd of=%s/userdata bs=4M conv=fsync" % BYNAME]
    say("流式写入 userdata（%s，手机上不暂存）…" % human(os.path.getsize(rootfs)))
    say("$ cat %s | adb shell %s" % (os.path.basename(rootfs), " ".join(cmd[2:])))
    with open(rootfs, "rb") as f:
        p = subprocess.run(cmd, stdin=f, capture_output=True, text=True)
    if p.returncode != 0:
        die("写入 userdata 失败（返回码 %d）：\n%s%s" % (p.returncode, p.stdout, p.stderr))
    say("userdata 写入完成")


def main():
    global ADB, FASTBOOT

    ap = argparse.ArgumentParser(description="OPPO R11s Debian rootfs 刷写工具（ext4 镜像直刷）")
    ap.add_argument("--yes", action="store_true", help="跳过确认")
    ap.add_argument("--verify", action="store_true", help="刷写前校验 SHA256")
    ap.add_argument("--list", action="store_true", help="列出设备后退出")
    ap.add_argument("--rootfs", help="rootfs 镜像路径（.img.gz）")
    ap.add_argument("--boot", help="boot.img 路径")
    ap.add_argument("--twrp", help="twrp-recovery.img 路径")
    ap.add_argument("--adb", help="adb 路径")
    ap.add_argument("--fastboot", help="fastboot 路径")
    a = ap.parse_args()

    ADB = a.adb or find_tool("adb")
    FASTBOOT = a.fastboot or find_tool("fastboot")
    if not ADB:
        die("找不到 adb。请安装 Android platform-tools，或把它放到本脚本同目录。")
    if not FASTBOOT:
        die("找不到 fastboot。请安装 Android platform-tools，或把它放到本脚本同目录。")

    if a.list:
        say("adb     : " + (adb_state() or "（无）"))
        p = subprocess.run([FASTBOOT, "devices"], capture_output=True, text=True)
        say("fastboot: " + ((p.stdout or "").strip() or "（无）"))
        return

    boot = a.boot or BOOT
    twrp = a.twrp or TWRP
    rootfs = a.rootfs or ROOTFS
    for f in (boot, twrp, rootfs):
        if not os.path.isfile(f):
            die("找不到文件：" + f)

    print()
    print("=" * 64)
    print("  OPPO R11s (SDM660) — Debian 13 刷写")
    print("=" * 64)
    say("boot    : %s (%s)" % (os.path.basename(boot), human(os.path.getsize(boot))))
    say("twrp    : %s (%s)" % (os.path.basename(twrp), human(os.path.getsize(twrp))))
    say("rootfs  : %s (%s)" % (os.path.basename(rootfs), human(os.path.getsize(rootfs))))
    print()
    say("⚠️  会清空 userdata 分区（全部数据）！")
    say("   刷机前请确认已备份。")
    print()

    if a.verify:
        verify_files([boot, twrp, rootfs])

    if not a.yes:
        try:
            ans = input("确认继续？输入 yes 回车：").strip().lower()
        except EOFError:
            ans = ""
        if ans != "yes":
            die("已取消", 2)

    # 1) 刷 TWRP 到 boot 分区
    print()
    say("[1/4] 刷 TWRP 到 boot 分区")
    p = subprocess.run([FASTBOOT, "devices"], capture_output=True, text=True)
    if not (p.stdout or "").strip():
        wait_fastboot()
    run([FASTBOOT, "flash", "boot", twrp])
    run([FASTBOOT, "reboot"])
    time.sleep(5)
    wait_adb()

    # 2) 流式写 userdata
    print()
    say("[2/4] 写入 rootfs 镜像（流式，无需暂存）")
    stream_rootfs(rootfs)

    # 3) 写回 boot.img
    print()
    say("[3/4] 写回 boot.img")
    adb("push", boot, "/tmp/boot.img")
    adb("shell", "dd if=/tmp/boot.img of=%s/boot bs=1M conv=fsync" % BYNAME)
    say("boot 写入完成")

    # 4) 重启
    print()
    say("[4/4] 重启")
    adb("reboot")
    print()
    say("完成。首次启动约 60~90 秒（会自动扩容文件系统）。")
    say("SSH: r11s@<IP>  密码 123456（首次登录后请改）")


if __name__ == "__main__":
    main()
