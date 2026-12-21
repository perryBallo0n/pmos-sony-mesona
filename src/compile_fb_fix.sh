#!/bin/sh
set -e
NATIVE=/home/pmos/.local/var/pmbootstrap/chroot_native
BUILDROOT=/home/pmos/.local/var/pmbootstrap/chroot_buildroot_armv7
SCRATCH=/mnt/c/Users/lucky/.gemini/antigravity/brain/4cc3a955-9972-404b-a7fd-59ede026cd50/scratch

mkdir -p "$NATIVE/tmp/sysroot"
if [ ! -e "$NATIVE/tmp/sysroot/usr/include/stdio.h" ]; then
  mount --bind "$BUILDROOT" "$NATIVE/tmp/sysroot"
fi

tr -d '\r' < "$SCRATCH/miro_fb_fix.c" > "$NATIVE/tmp/miro_fb_fix.c"

chroot "$NATIVE" /usr/bin/armv7-alpine-linux-musleabihf-gcc \
  --sysroot=/tmp/sysroot -shared -fPIC -O2 -Wall -Wextra \
  /tmp/miro_fb_fix.c -ldl -o /tmp/libmiro_fb_fix.so

cp "$NATIVE/tmp/libmiro_fb_fix.so" "$SCRATCH/libmiro_fb_fix.so"
file "$SCRATCH/libmiro_fb_fix.so"
ls -la "$SCRATCH/libmiro_fb_fix.so"
python3 -m py_compile "$SCRATCH/miro-lock.py" "$SCRATCH/miro-powerd.py"
echo "PY_COMPILE_OK"
