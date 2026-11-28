#!/usr/bin/env python3
"""
Pack an Android boot image for the OPPO R11s (SDM660) with a *custom ramdisk*.

Unlike pack_boot.py (which keeps the ramdisk from a reference image), this one
takes kernel + ramdisk and reuses only the header layout / cmdline of the
reference image.
"""
import argparse
import struct

PAGE = 4096


def pad(data):
    rem = len(data) % PAGE
    return data if rem == 0 else data + b"\0" * (PAGE - rem)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--reference", required=True)
    ap.add_argument("--kernel", required=True, help="Image.gz with appended DTB")
    ap.add_argument("--ramdisk", required=True)
    ap.add_argument("--out", required=True)
    ap.add_argument("--cmdline", default=None)
    args = ap.parse_args()

    raw = open(args.reference, "rb").read()
    if raw[:8] != b"ANDROID!":
        raise SystemExit("reference is not an Android boot image")
    (ks, ka, rs, ra, ss, sa, ta, ps) = struct.unpack("<8I", raw[8:40])
    if ps not in (2048, 4096, 8192):
        raise SystemExit("bad page size %d" % ps)

    kernel = open(args.kernel, "rb").read()
    ramdisk = open(args.ramdisk, "rb").read()

    header = bytearray(raw[:ps])
    struct.pack_into("<I", header, 8, len(kernel))
    struct.pack_into("<I", header, 16, len(ramdisk))
    struct.pack_into("<I", header, 24, 0)          # no second stage
    struct.pack_into("<I", header, 40, 0)          # no separate DT area
    if args.cmdline is not None:
        cmd = args.cmdline.encode()
        header[64:64 + 512] = cmd + b"\0" * (512 - len(cmd))

    blob = bytes(header) + pad(kernel) + pad(ramdisk)
    with open(args.out, "wb") as fh:
        fh.write(blob)

    print("%s" % args.out)
    print("  size    : %d" % len(blob))
    print("  kernel  : %d" % len(kernel))
    print("  ramdisk : %d" % len(ramdisk))
    print("  cmdline : %s" % header[64:64 + 512].split(b"\0")[0].decode())


if __name__ == "__main__":
    main()
