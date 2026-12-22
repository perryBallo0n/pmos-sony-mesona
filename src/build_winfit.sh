#!/bin/sh
set -eu

src=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
out=${1:-miro-winfit}
cc=${CC:-cc}
pc=${PKG_CONFIG:-pkg-config}
features='x11 libxfconf-0'
cflags=$($pc --cflags $features)
libs=$($pc --libs $features)

# Compiler, pkg-config, and flag variables can point at an ARMv7 sysroot.
$cc -std=c11 -O2 -Wall -Wextra ${CPPFLAGS:-} ${CFLAGS:-} $cflags \
    "$src/miro-winfit.c" ${LDFLAGS:-} -o "$out" $libs
