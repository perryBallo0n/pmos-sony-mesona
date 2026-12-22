#!/bin/sh
set -eu

repo=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
cm=${CM_TREE:-/root/cm12.1}
product=$cm/out/target/product/mesona
out=${1:-boot-pmos-final.img}
work=$(mktemp -d)
trap 'rm -rf -- "$work"' EXIT
trap 'exit 1' HUP INT TERM

ramdisk=$work/rd
mkdir -p "$ramdisk/sbin" "$ramdisk/bin" "$ramdisk/dev/pts" "$ramdisk/dev/shm" \
    "$ramdisk/dev/input" "$ramdisk/dev/block" "$ramdisk/proc" "$ramdisk/sys" \
    "$ramdisk/tmp" "$ramdisk/sysroot" "$ramdisk/etc" "$ramdisk/usr/bin" "$ramdisk/lib"
install -m 0644 "$product/root/logo.rle" "$ramdisk/logo.rle"
install -m 0755 "$product/utilities/busybox" "$ramdisk/sbin/busybox"
# Ensure LF for BusyBox even when the source was checked out on Windows.
tr -d '\r' < "$repo/configs/miro-initramfs.init" > "$ramdisk/sbin/init.sh"
chmod 0755 "$ramdisk/sbin/init.sh"
ln -s /sbin/busybox "$ramdisk/bin/sh"
ln -s /sbin/busybox "$ramdisk/sbin/sh"
ln -s sbin/init.sh "$ramdisk/init"

"${MIRO_MKBOOTFS:-$cm/out/host/linux-x86/bin/mkbootfs}" "$ramdisk" > "$work/initramfs.cpio"
gzip -n -c "$work/initramfs.cpio" > "$work/initramfs.gz"
${HOST_CC:-cc} -std=c11 -O2 -Wall -Wextra "$repo/src/miro-mkbootelf.c" -o "$work/miro-mkbootelf"
"$work/miro-mkbootelf" "$product/kernel" "$work/initramfs.gz" \
    "$cm/device/sony/mesona/config/cmdline.txt" "$work/boot.img"
install -m 0644 "$work/boot.img" "$out"
sha256sum "$out"
