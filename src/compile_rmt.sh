#!/bin/sh
set -e
NATIVE=/home/pmos/.local/var/pmbootstrap/chroot_native
BUILDROOT=/home/pmos/.local/var/pmbootstrap/chroot_buildroot_armv7
SCRATCH=/mnt/c/Users/lucky/.gemini/antigravity/brain/4cc3a955-9972-404b-a7fd-59ede026cd50/scratch

mkdir -p "$NATIVE/tmp/sysroot"
if [ ! -e "$NATIVE/tmp/sysroot/usr/include/stdio.h" ]; then
  mount --bind "$BUILDROOT" "$NATIVE/tmp/sysroot"
fi

tr -d '\r' < "$SCRATCH/miro-rmt-storage.c" > "$NATIVE/tmp/miro-rmt-storage.c"

chroot "$NATIVE" /usr/bin/armv7-alpine-linux-musleabihf-gcc \
  --sysroot=/tmp/sysroot -D_FILE_OFFSET_BITS=64 -O2 -Wall -Wextra \
  /tmp/miro-rmt-storage.c -o /tmp/miro-rmt-storage

cp "$NATIVE/tmp/miro-rmt-storage" "$SCRATCH/miro-rmt-storage"
file "$SCRATCH/miro-rmt-storage"
ls -la "$SCRATCH/miro-rmt-storage"
