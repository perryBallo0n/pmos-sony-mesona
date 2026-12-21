#!/bin/sh
set -e
SRC=/mnt/c/Users/lucky/.gemini/antigravity/brain/4cc3a955-9972-404b-a7fd-59ede026cd50/scratch/miro-fbcon.c
OUT=/mnt/c/Users/lucky/.gemini/antigravity/brain/4cc3a955-9972-404b-a7fd-59ede026cd50/scratch/miro-fbcon
NATIVE=/home/pmos/.local/var/pmbootstrap/chroot_native
ARMV7=/home/pmos/.local/var/pmbootstrap/chroot_buildroot_armv7

cp "$SRC" "$NATIVE/tmp/miro-fbcon.c"
# Check if cross-compiler runs inside chroot_native with sysroot bind/path
if [ -d "$NATIVE/usr/armv7-alpine-linux-musleabihf/usr/include" ]; then
  echo "Using chroot_native cross-gcc directly"
  chroot "$NATIVE" /usr/bin/armv7-alpine-linux-musleabihf-gcc -O2 -Wall -Wextra -s -o /tmp/miro-fbcon /tmp/miro-fbcon.c
  cp "$NATIVE/tmp/miro-fbcon" "$OUT"
else
  echo "Checking binfmt/qemu for chroot_buildroot_armv7"
  ls -la "$ARMV7/usr/bin/gcc" "$NATIVE/usr/bin/qemu-arm" 2>&1 || true
  cp "$SRC" "$ARMV7/tmp/miro-fbcon.c"
  mkdir -p "$NATIVE/tmp/sysroot"
  mount --bind "$ARMV7" "$NATIVE/tmp/sysroot"
  trap 'umount "$NATIVE/tmp/sysroot" 2>/dev/null || true' EXIT
  chroot "$NATIVE" /usr/bin/armv7-alpine-linux-musleabihf-gcc --sysroot=/tmp/sysroot -O2 -Wall -Wextra -s -o /tmp/miro-fbcon /tmp/miro-fbcon.c
  cp "$NATIVE/tmp/miro-fbcon" "$OUT"
fi
file "$OUT"
ls -la "$OUT"
