#!/usr/bin/env python3
"""Dump what the display controller is actually scanning out (root, on-device).

Reads the active CRTC's primary framebuffer through the DRM ioctl API, mmaps its
dma-buf, prints statistics and writes a downscaled PPM.  Needed because mutter's
own screenshot API captures an offscreen buffer, which can be black even when the
panel shows something.

Usage: drmdump.py [/dev/dri/card0] [/tmp/scanout.ppm]
"""
import array
import fcntl
import mmap
import os
import struct
import sys

DRM_IOCTL_BASE = 0x64


def iowr(nr, size):
    """_IOWR('d', nr, <struct of `size` bytes>)"""
    return (3 << 30) | (size << 16) | (DRM_IOCTL_BASE << 8) | nr


RES_SIZE = 64          # struct drm_mode_card_res
CRTC_SIZE = 104        # struct drm_mode_crtc (incl. drm_mode_modeinfo)
FB2_SIZE = 104         # struct drm_mode_fb_cmd2
PRIME_SIZE = 12        # struct drm_prime_handle

GETRESOURCES = iowr(0xA0, RES_SIZE)
GETCRTC = iowr(0xA1, CRTC_SIZE)
GETFB2 = iowr(0xB6, FB2_SIZE)
PRIME_HANDLE_TO_FD = iowr(0xC4, PRIME_SIZE)

DRM_CLOEXEC = 0x80000000
DRM_RDWR = 0x2

FOURCC = {
    0x34325258: "XR24/XRGB8888",
    0x34325241: "AR24/ARGB8888",
    0x34324258: "XB24/XBGR8888",
    0x34324241: "AB24/ABGR8888",
}


def main():
    card = sys.argv[1] if len(sys.argv) > 1 else "/dev/dri/card0"
    out = sys.argv[2] if len(sys.argv) > 2 else "/tmp/scanout.ppm"
    fd = os.open(card, os.O_RDWR)

    # --- resources -> crtc ids ------------------------------------------------
    buf = bytearray(RES_SIZE)
    fcntl.ioctl(fd, GETRESOURCES, buf)
    counts = struct.unpack_from("<IIII", buf, 32)      # fbs, crtcs, connectors, encoders
    nfb, ncrtc = counts[0], counts[1]
    ids = array.array("I", [0] * ncrtc)
    fbs = array.array("I", [0] * nfb)
    buf = bytearray(RES_SIZE)
    struct.pack_into("<IIII", buf, 32, nfb, ncrtc, 0, 0)
    struct.pack_into("<Q", buf, 0, fbs.buffer_info()[0])  # fb_id_ptr
    struct.pack_into("<Q", buf, 8, ids.buffer_info()[0])  # crtc_id_ptr
    fcntl.ioctl(fd, GETRESOURCES, buf)
    crtcs = list(ids)
    fb_ids = [i for i in fbs if i]
    print("crtcs:", crtcs)

    # --- find the active crtc -------------------------------------------------
    target = None
    for cid in crtcs:
        buf = bytearray(CRTC_SIZE)
        struct.pack_into("<I", buf, 12, cid)              # crtc_id
        fcntl.ioctl(fd, GETCRTC, buf)
        fb_id = struct.unpack_from("<I", buf, 16)[0]
        mode_valid = struct.unpack_from("<I", buf, 32)[0]
        hdisp = struct.unpack_from("<H", buf, 40)[0]
        vdisp = struct.unpack_from("<H", buf, 50)[0]
        print("  crtc %d: fb=%d mode_valid=%d %dx%d" % (cid, fb_id, mode_valid, hdisp, vdisp))
        if mode_valid and fb_id and target is None:
            target = (fb_id, hdisp, vdisp)

    if target is None:
        print("no active crtc with a framebuffer")
        return 1

    fb_id, w, h = target
    print("known fbs:", fb_ids)
    chosen = None
    for cand in [fb_id] + [f for f in fb_ids if f != fb_id]:
        buf = bytearray(FB2_SIZE)
        struct.pack_into("<I", buf, 0, cand)
        try:
            fcntl.ioctl(fd, GETFB2, buf)
        except OSError as exc:
            print("  fb %d: GETFB2 failed: %s" % (cand, exc))
            continue
        cw, ch = struct.unpack_from("<II", buf, 4)
        print("  fb %d: %dx%d" % (cand, cw, ch))
        if chosen is None and cw == w and ch == h:
            chosen = (cand, bytes(buf))
    if chosen is None:
        print("no usable framebuffer with the crtc size")
        return 1
    fb_id = chosen[0]
    buf = bytearray(chosen[1])
    bw, bh, fmt = struct.unpack_from("<III", buf, 4)
    handle = struct.unpack_from("<I", buf, 20)[0]
    pitch = struct.unpack_from("<I", buf, 36)[0]
    offset = struct.unpack_from("<I", buf, 52)[0]
    modifier = struct.unpack_from("<Q", buf, 72)[0]
    print("fb %d: %dx%d fmt=0x%08x (%s) pitch=%d off=%d modifier=0x%016x"
          % (fb_id, bw, bh, fmt, FOURCC.get(fmt, "?"), pitch, offset, modifier))

    # --- map the dma-buf ------------------------------------------------------
    pbuf = bytearray(PRIME_SIZE)
    struct.pack_into("<IIi", pbuf, 0, handle, DRM_CLOEXEC | DRM_RDWR, -1)
    fcntl.ioctl(fd, PRIME_HANDLE_TO_FD, pbuf)
    dfd = struct.unpack_from("<i", pbuf, 8)[0]
    size = offset + pitch * bh
    mm = mmap.mmap(dfd, size, mmap.MAP_SHARED, mmap.PROT_READ)
    data = mm[offset:offset + pitch * bh]
    mm.close()
    os.close(dfd)

    words = memoryview(data).cast("I")
    xs = list(range(0, bw, 8))
    ys = list(range(0, bh, 8))
    black = 0
    hist = {}
    for y in ys:
        row = y * pitch // 4
        for x in xs:
            rgb = words[row + x] & 0xFFFFFF
            if rgb <= 0x101010:
                black += 1
            else:
                q = ((rgb >> 16 & 0xFF) // 32, (rgb >> 8 & 0xFF) // 32, (rgb & 0xFF) // 32)
                hist[q] = hist.get(q, 0) + 1
    sampled = len(xs) * len(ys)
    print("sample %d px: black=%.1f%% buckets=%d"
          % (sampled, 100.0 * black / sampled, len(hist)))
    for q, n in sorted(hist.items(), key=lambda kv: -kv[1])[:6]:
        print("   bucket %s : %.1f%%" % (q, 100.0 * n / sampled))

    print("row bands (non-black %):")
    for y0 in range(0, bh, 60):
        nb = n = 0
        for y in range(y0, min(y0 + 60, bh), 4):
            row = y * pitch // 4
            for x in range(0, bw, 8):
                n += 1
                if (words[row + x] & 0xFFFFFF) > 0x101010:
                    nb += 1
        if n:
            print("   %4d-%4d  %5.1f%%"
                  % (y0, min(y0 + 60, bh) - 1, 100.0 * nb / n))

    # --- downscaled PPM -------------------------------------------------------
    sw, sh = bw // 4, bh // 4
    out_buf = bytearray()
    for y in range(sh):
        row = (y * 4) * pitch // 4
        for x in range(sw):
            v = words[row + x * 4]
            out_buf += bytes((v >> 16 & 0xFF, v >> 8 & 0xFF, v & 0xFF))
    with open(out, "wb") as fh:
        fh.write(b"P6\n%d %d\n255\n" % (sw, sh))
        fh.write(bytes(out_buf))
    print("wrote", out)
    os.close(fd)
    return 0


if __name__ == "__main__":
    sys.exit(main())
