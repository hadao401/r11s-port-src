#!/usr/bin/env python3
"""
Pack an Android boot image for the OPPO R11s (SDM660).

The header, the ramdisk and the cmdline are copied verbatim from a reference
image (boot-arch/boot5.img by default); only the kernel payload - which is
Image.gz with the device tree appended, exactly like the image that already
boots - is replaced.  Keeping every other byte identical means the only
variable between two images is the kernel/DTB.
"""

import argparse
import hashlib
import os
import struct
import sys

PAGE = 4096


def pad(data, page=PAGE):
    rem = len(data) % page
    return data if rem == 0 else data + b"\0" * (page - rem)


def read_boot(path):
    with open(path, "rb") as fh:
        raw = fh.read()

    if raw[:8] != b"ANDROID!":
        raise SystemExit("%s: not an Android boot image" % path)

    (kernel_size, kernel_addr, ramdisk_size, ramdisk_addr, second_size,
     second_addr, tags_addr, page_size) = struct.unpack("<8I", raw[8:40])
    dt_size = struct.unpack("<I", raw[40:44])[0]

    if page_size not in (2048, 4096, 8192, 16384, 65536):
        raise SystemExit("%s: implausible page size %d" % (path, page_size))

    return {
        "raw": raw,
        "page_size": page_size,
        "kernel_size": kernel_size,
        "ramdisk_size": ramdisk_size,
        "second_size": second_size,
        "dt_size": dt_size,
        "header": raw[:page_size],
    }


def repack(src, kernel_file, out, cmdline=None):
    info = read_boot(src)
    page = info["page_size"]

    with open(kernel_file, "rb") as fh:
        kernel = fh.read()

    # where each region starts in the reference image
    def pages(n):
        return ((n + page - 1) // page) * page

    k_off = page
    r_off = k_off + pages(info["kernel_size"])
    s_off = r_off + pages(info["ramdisk_size"])
    d_off = s_off + pages(info["second_size"])

    ramdisk = info["raw"][r_off:r_off + info["ramdisk_size"]]
    second = info["raw"][s_off:s_off + info["second_size"]]
    dt = info["raw"][d_off:d_off + info["dt_size"]]

    if len(ramdisk) != info["ramdisk_size"]:
        raise SystemExit("reference image is truncated (ramdisk)")

    header = bytearray(info["header"])
    struct.pack_into("<I", header, 8, len(kernel))
    if cmdline is not None:
        cmd = cmdline.encode()
        if len(cmd) > 511:
            raise SystemExit("cmdline too long")
        header[64:64 + 512] = cmd + b"\0" * (512 - len(cmd))

    blob = bytes(header) + pad(kernel, page) + pad(ramdisk, page)
    if second:
        blob += pad(second, page)
    if dt:
        blob += pad(dt, page)

    with open(out, "wb") as fh:
        fh.write(blob)

    sha = hashlib.sha256(blob).hexdigest()
    print("%s" % out)
    print("  size      : %d bytes" % len(blob))
    print("  kernel    : %d bytes (%s)" % (len(kernel), kernel_file))
    print("  ramdisk   : %d bytes (unchanged)" % len(ramdisk))
    print("  cmdline   : %s" % header[64:64 + 512].split(b"\0")[0].decode())
    print("  sha256    : %s" % sha)
    return sha


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--reference", default="/home/maoist/r11s/r11s/boot-arch/boot5.img")
    ap.add_argument("--kernel", required=True, help="Image.gz with appended DTB")
    ap.add_argument("--out", required=True)
    ap.add_argument("--cmdline", default=None, help="override the cmdline")
    args = ap.parse_args()

    repack(args.reference, args.kernel, args.out, args.cmdline)


if __name__ == "__main__":
    main()
