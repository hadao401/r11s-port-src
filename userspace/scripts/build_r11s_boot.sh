#!/bin/bash
#
# Build an OPPO R11s (SDM660) boot image from linux-sdm660-oppor11_s.
#
#   ./build_r11s_boot.sh                 # keep the DTB's panel-name (currently "auto")
#   ./build_r11s_boot.sh ams596w401      # bake a specific candidate into the DTB
#   ./build_r11s_boot.sh auto boot7.img  # explicit output name
#
# Output: boot-arch/<name>.img (default boot6.img)
#
set -euo pipefail

WS=/home/maoist/r11s/r11s
KERNEL=$WS/linux-sdm660-oppor11_s
TOOLCHAIN=/home/maoist/r11s/toolchain
BOOT_ARCH=$WS/boot-arch

PANEL="${1:-}"
OUT="${2:-boot6.img}"

export PATH=$TOOLCHAIN/usr/bin:$PATH
# the cross binutils in the extracted .deb need their shared libs, which live
# under $TOOLCHAIN/usr/lib/x86_64-linux-gnu and are not in the default path
export LD_LIBRARY_PATH=$TOOLCHAIN/usr/lib/x86_64-linux-gnu

DTB_SRC=$KERNEL/arch/arm64/boot/dts/qcom/sdm660-oppo-r11s.dts

if [ -n "$PANEL" ]; then
	echo "==> baking panel-name = \"$PANEL\" into the device tree"
	sed -i "s/^\(\s*\)panel-name = \".*\";/\1panel-name = \"$PANEL\";/" "$DTB_SRC"
	grep -n 'panel-name' "$DTB_SRC"
fi

echo "==> building kernel"
make -C "$KERNEL" ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- -j"$(nproc)" Image.gz

echo "==> building device tree"
make -C "$KERNEL" ARCH=arm64 CROSS_COMPILE=aarch64-linux-gnu- -j"$(nproc)" qcom/sdm660-oppo-r11s.dtb

echo "==> appending device tree to the kernel image"
cat "$KERNEL/arch/arm64/boot/Image.gz" \
    "$KERNEL/arch/arm64/boot/dts/qcom/sdm660-oppo-r11s.dtb" \
    > "$BOOT_ARCH/Image.gz-dtb.new"

echo "==> packing boot image"
python3 "$WS/pack_boot.py" \
	--reference "$BOOT_ARCH/boot5.img" \
	--kernel "$BOOT_ARCH/Image.gz-dtb.new" \
	--out "$BOOT_ARCH/$OUT"

echo
echo "flash with:"
echo "  fastboot flash boot $BOOT_ARCH/$OUT"
