#!/bin/sh
set -e
NATIVE=/home/pmos/.local/var/pmbootstrap/chroot_native
BUILDROOT=/home/pmos/.local/var/pmbootstrap/chroot_buildroot_armv7
SCRATCH=/mnt/c/Users/lucky/.gemini/antigravity/brain/4cc3a955-9972-404b-a7fd-59ede026cd50/scratch

mkdir -p "$NATIVE/tmp/sysroot"
if [ ! -e "$NATIVE/tmp/sysroot/usr/include/stdio.h" ]; then
  mount --bind "$BUILDROOT" "$NATIVE/tmp/sysroot"
fi

tr -d '\r' < "$SCRATCH/miro-checkpw.c" > "$NATIVE/tmp/miro-checkpw.c"

chroot "$NATIVE" /usr/bin/armv7-alpine-linux-musleabihf-gcc \
  --sysroot=/tmp/sysroot -O2 -Wall -Wextra \
  /tmp/miro-checkpw.c -o /tmp/miro-checkpw

cp "$NATIVE/tmp/miro-checkpw" "$SCRATCH/miro-checkpw"
file "$SCRATCH/miro-checkpw"
ls -la "$SCRATCH/miro-checkpw"
