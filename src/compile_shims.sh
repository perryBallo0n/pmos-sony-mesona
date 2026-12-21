#!/bin/sh
set -e
NATIVE=/home/pmos/.local/var/pmbootstrap/chroot_native
BUILDROOT=/home/pmos/.local/var/pmbootstrap/chroot_buildroot_armv7
SCRATCH=/mnt/c/Users/lucky/.gemini/antigravity/brain/4cc3a955-9972-404b-a7fd-59ede026cd50/scratch

mkdir -p "$NATIVE/tmp/sysroot"
if [ ! -e "$NATIVE/tmp/sysroot/usr/include/stdio.h" ]; then
  mount --bind "$BUILDROOT" "$NATIVE/tmp/sysroot"
fi

tr -d '\r' < "$SCRATCH/miro_compat.c" > "$NATIVE/tmp/miro_compat.c"
tr -d '\r' < "$SCRATCH/miro_nm_fix.c" > "$NATIVE/tmp/miro_nm_fix.c"

chroot "$NATIVE" /usr/bin/armv7-alpine-linux-musleabihf-gcc \
  --sysroot=/tmp/sysroot -shared -fPIC -O2 -Wall -Wextra \
  /tmp/miro_compat.c -ldl -o /tmp/libmiro_compat.so

chroot "$NATIVE" /usr/bin/armv7-alpine-linux-musleabihf-gcc \
  --sysroot=/tmp/sysroot -shared -fPIC -O2 -Wall -Wextra \
  /tmp/miro_nm_fix.c -ldl -o /tmp/libmiro_nm_fix.so

cp "$NATIVE/tmp/libmiro_compat.so" "$SCRATCH/libmiro_compat.so"
cp "$NATIVE/tmp/libmiro_nm_fix.so" "$SCRATCH/libmiro_nm_fix.so"

file "$SCRATCH/libmiro_compat.so" "$SCRATCH/libmiro_nm_fix.so"
ls -la "$SCRATCH/libmiro_compat.so" "$SCRATCH/libmiro_nm_fix.so"
